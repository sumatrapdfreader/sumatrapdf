/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#if defined(SUMATRA_NG)
#include "VirtKeys.h"
#endif
#include "base/Pixmap.h"
#include "base/WinDynCalls.h"
#include "base/DirScan.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/FileWatcher.h"
#include "base/GuessFileType.h"
#include "base/SquareTreeParser.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/Launch.h"
#include "base/Http.h"
#include "base/Dict.h"
#include "base/Archive.h"
#include "base/Timer.h"
#include "base/CmdLineArgs.h"
#include "gui/UIModels.h"
#include "gui/BrowserView.h"
#include "gui/PlatformFont.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"
#include "DocProperties.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "PdfDarkMode.h"
#include "Annotation.h"
#include "FormFields.h"
#include "PdfTools.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "MarkdownToc.h"
#include "EmbeddedResources.h"
#include "PalmDbReader.h"
#include "EbookBase.h"
#include "EbookDoc.h"
#include "MobiDoc.h"
#include "DisplayModel.h"
#include "ConfigureViewDialog.h"
#include "FileHistory.h"
#include "PdfSync.h"
#include "RenderCache.h"
#include "PdfCad.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ContentEditCommon.h"
#include "AnnotPlacement.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "PdfToolsCommon.h"
#include "UpdateCheck.h"
#include "Commands.h"
#include "Flags.h"
#include "AppSettings.h"
#include "AppTools.h"
#include "RefHover.h"
#include "CanvasCommon.h"
#include "ExternalViewers.h"
#include "Favorites.h"
#include "FileThumbnails.h"
#include "Menu.h"
#include "MenuCommon.h"
#include "ImageReader.h"
#include "PngOptimizer.h"
#include "Print.h"
#include "SearchAndDDE.h"
#include "Selection.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "KeyboardHelp.h"
#include "SelectionToolbar.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "Screenshot.h"
#include "GlobalHotkeys.h"
#include "ImageSaveCropResize.h"
#include "StressTesting.h"
#include "HomePage.h"
#include "DocumentProperties.h"
#include "DocumentPropertiesCommon.h"
#include "TabGroupsManage.h"
#include "TableOfContents.h"
#include "Tabs.h"
#include "Toolbar.h"
#include "FindBar.h"
#include "Translations.h"
#include "SumatraConfig.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "SelectionTranslate.h"
#include "SelectionTranslateCommon.h"
#include "Cli.h"
#include "SelectionHandlers.h"
#include "GoogleLens.h"
#include "CommandPalette.h"
#include "SumatraDialogs.h"
#include "NavFilesInFolder.h"
#include "Installer.h"
#include "Theme.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "ExplorerQuickLook.h"
#include "PagePosition.h"
#include "Accelerators.h"
#include "ChmDump.h"
#include "ExifDump.h"
#include "HangDetector.h"
#include "PrintWin11.h"
#include "SumatraControl.h"
#include "Version.h"
#include "SumatraPDF.h"
#include "PerfLog.h"
#include "SumatraPDFCommon.h"
#include "MouseMode.h"
#include "ToolbarCommon.h"
#include "RestrictedUseConfig.h"
#include "VirtualDesktop.h"

Kind kNotifPersistentWarning = "persistentWarning";
Kind kNotifDocErrors = "docErrors";
Kind kNotifDefaultApp = "defaultApp";
Kind kNotifThumbnailProgress = "thumbnailProgress";

#include "SumatraLog.h"

static void CreateThumbnailFromFileAsync(FileState* ds, EngineBase* engine, int pageNo);
static void RememberThumbnailPage(Str path, int pageNo);
static int ThumbnailPageOf(Str path);

// in restricted mode, some features can be disabled (such as
// opening files, printing, following URLs), so that SumatraPDF
// can be used as a PDF reader on locked down systems
static Perm gPolicyRestrictions = Perm::All;

// only the listed protocols will be passed to the OS for
// opening in e.g. a browser or an email client (ignored,
// if gPolicyRestrictions doesn't contain Perm::DiskAccess)
StrVec gAllowedLinkProtocols;

// only files of the listed perceived types will be opened
// externally by LinkHandler::LaunchFile (i.e. when clicking
// on an in-document link); examples: "audio", "video", ...
StrVec gAllowedFileTypes;

// A document is usually loaded on a worker thread, where walking the file
// history (only ever touched on the UI thread) would race with it changing.
// Such loads copy the settings before leaving the UI thread and park the copy
// here for the engine to pick up.
static thread_local FileEBookUI* gLoadThreadFileEBookUI;

void SetLoadThreadFileEBookUI(FileEBookUI* v) {
    gLoadThreadFileEBookUI = v;
}

// per-document overrides of the ebook settings, null unless this document has
// an EBookUI block in FileStates (#4600)
FileEBookUI* GetFileEBookUI(Str filePath) {
    if (!uitask::IsMainUIThread()) {
        return gLoadThreadFileEBookUI;
    }
    if (!gSettings || len(filePath) == 0) {
        return nullptr;
    }
    FileState* fs = FileHistoryFindByPath(filePath);
    return fs ? fs->eBookUI : nullptr;
}

static void TranslateMouseModeCommandNames();
static void TranslateToolbarModeCommandNames();
static void SetToolbarModeForWindow(MainWindow* win, int mode);
static TempStr ToolbarModeCommandNameTemp(int mode);

void SetCurrentLang(Str langCode) {
    if (len(langCode) == 0) {
        return;
    }
    str::ReplaceWithCopy(&gSettings->uiLanguage, langCode);
    trans::SetCurrentLangByCode(gSettings->uiLanguage);
    SetGuiFontLang(gSettings->uiLanguage);
    // their names are made when the settings load (#6713)
    TranslateThemeCommandNames();
    TranslateMouseModeCommandNames();
    TranslateToolbarModeCommandNames();
}

void InitializePolicies(bool restrict) {
    // default configuration should be to restrict everything
    ReportIf(gPolicyRestrictions != Perm::All);
    ReportIf(len(gAllowedLinkProtocols) != 0 || len(gAllowedFileTypes) != 0);

    // the -restrict command line flag overrides any sumatrapdfrestrict.ini configuration
    if (restrict) {
        gPolicyRestrictions = Perm::RestrictedUse;
        return;
    }

    // allow to restrict SumatraPDF's functionality from an INI file in the
    // same directory as SumatraPDF.exe (see ../docs/sumatrapdfrestrict.ini)
    // (if the file isn't there, everything is allowed)
    TempStr restrictPath = GetPathInExeDirTemp(Str(kRestrictionsFileName));
    if (!file::Exists(restrictPath)) {
        Split(&gAllowedLinkProtocols, StrL(kDefaultLinkProtocols), StrL(","));
        Split(&gAllowedFileTypes, StrL(kDefaultFilePerceivedTypes), StrL(","));
        return;
    }

    Str restrictData = file::ReadFile(restrictPath);
    AutoFree freeRestrictData(restrictData.s);
    SquareTreeNode* root = ParseSquareTree(restrictData);
    AutoDelete delRoot(root);
    SquareTreeNode* polsec = root ? root->GetChild(StrL("Policies")) : nullptr;
    gPolicyRestrictions = Perm::RestrictedUse;
    // if the restriction file is broken, err on the side of full restriction
    if (!polsec) {
        return;
    }

    // enable policies as indicated in sumatrapdfrestrict.ini
    for (int i = 0; i < RestrictedUseFeatureCount(); i++) {
        Str name = RestrictedUseFeatureName(i);
        Str val = polsec->GetValue(name);
        if (val && ParseInt(val) != 0) {
            gPolicyRestrictions = gPolicyRestrictions | RestrictedUseFeaturePerm(i);
        }
    }

    // determine the list of allowed link protocols and perceived file types
    if ((gPolicyRestrictions & Perm::DiskAccess) != (Perm)0) {
        Str value = polsec->GetValue(StrL("LinkProtocols"));
        if (value) {
            TempStr protocols = str::DupTemp(value);
            str::ToLowerInPlace(protocols);
            str::TransCharsInPlace(protocols, StrL(" :;"), StrL(",,,"));
            Split(&gAllowedLinkProtocols, protocols, StrL(","), true);
        }
        value = polsec->GetValue(StrL("SafeFileTypes"));
        if (value) {
            TempStr protocols = str::DupTemp(value);
            str::ToLowerInPlace(protocols);
            str::TransCharsInPlace(protocols, StrL(" :;"), StrL(",,,"));
            Split(&gAllowedFileTypes, protocols, StrL(","), true);
        }
    }
}

void RestrictPolicies(Perm revokePermission) {
    gPolicyRestrictions = (gPolicyRestrictions | Perm::RestrictedUse) & ~revokePermission;
}

bool HasPermission(Perm permission) {
    return (permission & gPolicyRestrictions) == permission;
}

bool CanAccessDisk() {
    return HasPermission(Perm::DiskAccess);
}

// TODO: could add a setting
bool AnnotationsAreDisabled() {
    if (!CanAccessDisk()) {
        // annotations must be saved back to a file so lack of disk access
        // implies no ability to edit annotations
        return true;
    }
    return false;
}

// Find the first window that has been produced from <file>
MainWindow* FindMainWindowBySyncFile(Str path, bool focusTab) {
    for (MainWindow* win : gWindows) {
        Vec<Rect> rects;
        int page;
        auto* dm = win->AsFixed();
        if (dm && dm->pdfSync && dm->pdfSync->SourceToDoc(path, 0, 0, &page, rects) != PDFSYNCERR_UNKNOWN_SOURCEFILE) {
            return win;
        }
        bool bringFore = focusTab && win->TabCount() > 1;
        if (!bringFore) {
            continue;
        }
        // bring a background tab to the foreground
        for (WindowTab* tab : win->Tabs()) {
            if (!IsCurrentTab(win, tab) && tab->AsFixed() && tab->AsFixed()->pdfSync &&
                tab->AsFixed()->pdfSync->SourceToDoc(path, 0, 0, &page, rects) != PDFSYNCERR_UNKNOWN_SOURCEFILE) {
                TabsSelect(win, win->GetTabIdx(tab));
                return win;
            }
        }
    }
    return nullptr;
}

bool gForceRtl = false;

bool IsUIRtl() {
    if (gForceRtl) {
        return true;
    }
    return trans::IsCurrLangRtl();
}

static bool ShouldSaveThumbnailImpl(FileState* ds, bool ifHasThumbnail) {
    // don't create thumbnails if we won't be needing them at all
    if (!HasPermission(Perm::SavePreferences)) {
        return false;
    }

    // don't materialize (hydrate) a cloud-only placeholder file just to make a
    // thumbnail. opening it would force a slow, possibly multi-minute download
    // (e.g. OneDrive "Files On-Demand" dehydrated file). issue #5756
    if (path::IsCloudPlaceholder(ds->filePath)) {
        logf("ShouldSaveThumbnail: skipping cloud placeholder '%s'\n", ds->filePath);
        return false;
    }

    // don't create thumbnails for files that won't need them anytime soon
    Vec<FileState*> list;
    FileHistoryGetHomePageOrder(list);
    int idx = VecFind(list, ds);
    if (idx < 0) {
        return false;
    }

    if (!ifHasThumbnail && HasThumbnail(ds)) {
        return false;
    }
    return true;
}

bool ShouldSaveThumbnail(FileState* ds) {
    return ShouldSaveThumbnailImpl(ds, false);
}

// like ShouldSaveThumbnail but true also when there already is a thumbnail:
// ThumbnailsType lastread replaces it when a document is closed
static bool ShouldRefreshThumbnail(FileState* ds) {
    return ShouldSaveThumbnailImpl(ds, true);
}

bool ScrollbarsAreHidden() {
    return ScrollbarModeFromPrefs() == kScrollbarHidden;
}

bool ScrollbarsUseOverlay() {
    int mode = ScrollbarModeFromPrefs();
    return mode == kScrollbarSmart || mode == kScrollbarOverlay;
}

SeqStrings gToolbarModeNames = "show\0hide\0overlay\0";

int ToolbarModeFromPrefs() {
    int idx = SeqStrIndexIS(gToolbarModeNames, gSettings->toolbar);
    return idx < 0 ? kToolbarShow : idx;
}

bool ToolbarModeIsHidden() {
    return ToolbarModeFromPrefs() == kToolbarHide;
}

void SetToolbarMode(int mode) {
    Str name = SeqStrByIndex(gToolbarModeNames, mode);
    if (len(name) == 0) {
        name = StrL("show");
        mode = kToolbarShow;
    }
    str::ReplaceWithCopy(&gSettings->toolbar, name);
    // keep the legacy bool in sync so old versions stay sane
    gSettings->showToolbar = (mode != kToolbarHide);
}

int FullscreenToolbarModeFromPrefs() {
    int idx = SeqStrIndexIS(gToolbarModeNames, gSettings->fullscreen.toolbar);
    return idx < 0 ? kToolbarHide : idx;
}

// the ShowToolbar bools are what 3.6 reads: keep them the same as the modes
void SyncLegacyToolbarSettings() {
    gSettings->showToolbar = ToolbarModeFromPrefs() != kToolbarHide;
    gSettings->fullscreen.showToolbar = FullscreenToolbarModeFromPrefs() != kToolbarHide;
}

void SetFullscreenToolbarMode(int mode) {
    Str name = SeqStrByIndex(gToolbarModeNames, mode);
    if (len(name) == 0) {
        name = StrL("hide");
        mode = kToolbarHide;
    }
    str::ReplaceWithCopy(&gSettings->fullscreen.toolbar, name);
    gSettings->fullscreen.showToolbar = (mode != kToolbarHide);
}

SeqStrings gToolbarPositionNames = "top\0bottom\0";

int ToolbarPositionFromPrefs() {
    int idx = SeqStrIndexIS(gToolbarPositionNames, gSettings->toolbarPosition);
    if (idx < 0) {
        idx = kToolbarTop;
    }
    return idx;
}

bool ToolbarAtBottom() {
    return ToolbarPositionFromPrefs() == kToolbarBottom;
}

TempStr BuildZoomString(float zoomLevel) {
    TempStr zoomLevelStr = ZoomLevelStr(zoomLevel);
    Str zoomStr = Tr("Zoom");
    return RtlPercentagesTemp(fmt("%s: %s", zoomStr, zoomLevelStr));
}

// Show the visible images of the current row in reading order. In Step
// One Page mode the row can begin before the first visible image.
static int CollectPageInfoPages(DocController* ctrl, int pageNo, int* pagesOut) {
    DisplayModel* dm = ctrl->AsFixed();
    if (!dm || IsSingle(dm->GetDisplayMode())) {
        pagesOut[0] = pageNo;
        return 1;
    }
    int first = dm->StepsOnePage() ? dm->startPage : dm->FirstPageInRow(pageNo);
    int last = dm->LastPageInRow(first);
    int n = 0;
    for (int p = first; p <= last && n < kMaxPageColumns; p++) {
        if (dm->PageVisible(p)) {
            pagesOut[n++] = p;
        }
    }
    if (!n) {
        pagesOut[n++] = pageNo;
    }
    return n;
}

// "Page: 37 / 120 (31%) · 100%", starting with the file name in full screen
// and presentation, where no title bar or tab shows it (#6492)
void UpdatePageInfoHelper(MainWindow* win, NotificationWnd* wnd, int pageNo) {
    DocController* ctrl = win->ctrl;
    if (!ctrl->ValidPageNo(pageNo)) {
        pageNo = ctrl->CurrentPageNo();
    }
    int nPages = ctrl->PageCount();
    TempStr pageInfo;
    if (ShowChapterUi(ctrl)) {
        Location loc = ctrl->LocationFromPageNo(pageNo);
        int chapterPages = ctrl->ChapterPageCount(loc.chapter);
        pageInfo = fmt("%s %d / %d, %s %d / %d", Tr("Chapter:"), loc.chapter, ctrl->ChapterCount(), Tr("Page:"),
                       loc.page, chapterPages);
    } else if (ctrl->HasPageLabels()) {
        TempStr label = ctrl->GetPageLabelTemp(pageNo);
        pageInfo = fmt("%s %s (%d / %d)", Tr("Page:"), label, pageNo, nPages);
    } else {
        pageInfo = fmt("%s %d / %d", Tr("Page:"), pageNo, nPages);
    }
    // of the whole document, also for a chaptered ebook
    int percentRead = (pageNo * 100) / std::max(nPages, 1);
    pageInfo = RtlPercentagesTemp(fmt("%s (%d%%)", pageInfo, percentRead));
    if (win->IsFullScreenOrPresentation()) {
        TempStr fileName = path::GetBaseNameTemp(ctrl->GetFilePath());
        pageInfo = str::JoinTemp(fileName, StrL(kPageInfoSep), pageInfo);
    }
    float zoomLevel = ctrl->GetZoomVirtual();
    auto zoomStr = BuildZoomString(zoomLevel);
    pageInfo = str::JoinTemp(pageInfo, StrL(kPageInfoSep), zoomStr);

    // Image extras (issue #4456). Document file name is already on the tab.
    DisplayModel* dm = ctrl->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine && IsEngineImages(engine)) {
        if (engine->kind == kindEngineImage) {
            // Single image file (or multi-frame TIFF/GIF): resolution · size · non-default DPI
            RectF box = engine->PageMediabox(pageNo);
            int w = (int)lroundf(box.dx);
            int h = (int)lroundf(box.dy);
            i64 imgSize = -1;
            EngineImagesGetPageFileInfo(engine, pageNo, nullptr, &imgSize);
            TempStr detail{};
            if (w > 0 && h > 0) {
                detail = fmt("%d x %d", w, h);
            }
            if (imgSize >= 0) {
                TempStr sizeStr = str::FormatSizeShortTemp(imgSize);
                detail = detail ? fmt("%s%s%s", detail, StrL(kPageInfoSep), sizeStr) : sizeStr;
            }
            // fileDPI defaults to 96; only show when the image reports something else
            float dpi = engine->fileDPI;
            if (dpi > 0.5f && fabsf(dpi - 96.0f) > 0.5f) {
                TempStr dpiStr = fmt("%.0f DPI", dpi);
                detail = detail ? fmt("%s%s%s", detail, StrL(kPageInfoSep), dpiStr) : dpiStr;
            }
            if (detail) {
                pageInfo = str::JoinTemp(pageInfo, StrL(kPageInfoSep), detail);
            }
        } else {
            // Comic / image folder: per-page name · dimensions · bytes
            int pages[kMaxPageColumns];
            int nShow = CollectPageInfoPages(ctrl, pageNo, pages);
            for (int i = 0; i < nShow; i++) {
                int p = pages[i];
                TempStr imgName{};
                i64 imgSize = -1;
                if (!EngineImagesGetPageFileInfo(engine, p, &imgName, &imgSize)) {
                    continue;
                }
                RectF box = engine->PageMediabox(p);
                int w = (int)lroundf(box.dx);
                int h = (int)lroundf(box.dy);
                TempStr detail{};
                auto appendPart = [&](TempStr part) {
                    if (len(part) == 0) {
                        return;
                    }
                    detail = detail ? fmt("%s%s%s", detail, StrL(kPageInfoSep), part) : part;
                };
                appendPart(imgName);
                if (w > 0 && h > 0) {
                    appendPart(fmt("%d x %d", w, h));
                }
                if (imgSize >= 0) {
                    appendPart(str::FormatSizeShortTemp(imgSize));
                }
                if (detail) {
                    pageInfo = str::JoinTemp(pageInfo, StrL(kPageInfoSep), detail);
                }
            }
        }
    }

    NotificationUpdateMessage(wnd, pageInfo);
}

//--- the page info bar (PageInfoLocation = bottom / bottom-overlay, #6494)

PageInfoBarMode GetPageInfoBarMode() {
    Str loc = gSettings->pageInfoLocation;
    if (str::EqI(loc, StrL("bottom"))) {
        return PageInfoBarMode::Bottom;
    }
    if (str::EqI(loc, StrL("bottom-overlay"))) {
        return PageInfoBarMode::BottomOverlay;
    }
    return PageInfoBarMode::Notification;
}

// the bar replaces the page info tip; Toggle Page Info shows and hides it
bool PageInfoBarShown(MainWindow* win) {
    if (!win || !win->pageInfoWanted || GetPageInfoBarMode() == PageInfoBarMode::Notification) {
        return false;
    }
    if (!win->IsDocLoaded() || !win->ctrl) {
        return false;
    }
    return win->windowMode != WindowMode::PresentationBlack && win->windowMode != WindowMode::PresentationWhite;
}

//--- the reading progress bar (ReadingProgressBarDy, #6572)

Color ProgressBarDoneColor() {
    return ThemeWindowLinkColor();
}

Color ProgressBarRestColor() {
    return ThemeControlBackgroundColor();
}

// A thin bar along the bottom of the canvas, ending bottomInset px above it, with
// the done part as far across as the current page is through the document.
// dpi converts the setting's points to px.
bool ProgressBarRects(MainWindow* win, Size canvas, int dpi, int bottomInset, Rect* doneOut, Rect* restOut) {
    float pt = gSettings->readingProgressBarDy;
    if (pt <= 0 || !win || !win->IsDocLoaded() || !win->AsFixed() || win->InPresentation()) {
        return false;
    }
    int dy = std::max((int)lroundf(pt * (float)dpi / 72.f), 1);
    int y = canvas.dy - bottomInset - dy;
    if (canvas.dx <= 0 || y < 0) {
        return false;
    }
    DocController* ctrl = win->ctrl;
    int nPages = std::max(ctrl->PageCount(), 1);
    int pageNo = limitValue(ctrl->CurrentPageNo(), 1, nPages);
    int doneDx = (int)(((i64)canvas.dx * pageNo) / nPages);
    *doneOut = Rect{0, y, doneDx, dy};
    *restOut = Rect{doneDx, y, canvas.dx - doneDx, dy};
    return true;
}

// the left half only changes with the document, and reads the disk and the
// document's properties: built once per document
struct PageInfoBarFileCache {
    DocController* ctrl = nullptr;
    Str path;
    Str left;
};
static PageInfoBarFileCache gPageInfoBarCache;

static void AppendBarPart(str::Builder& out, Str part) {
    if (len(part) == 0) {
        return;
    }
    if (len(out) > 0) {
        out.Append(StrL(kPageInfoSep));
    }
    out.Append(part);
}

// "PDF 1.7", "EPUB", "Folder"
static TempStr FileFormatNameTemp(DocController* ctrl, EngineBase* engine) {
    Str path = ctrl->GetFilePath();
    if (engine && engine->kind == kindEngineMupdf) {
        TempStr ver = engine->GetPropertyTemp(DocProp::PdfVersion);
        if (len(ver) > 0) {
            return fmt("PDF %s", ver);
        }
    }
    if (engine && engine->kind == kindEngineImageDir) {
        return str::DupTemp(Tr("Folder"));
    }
    TempStr ext = path::GetExtTemp(path);
    if (len(ext) < 2) {
        return {};
    }
    TempStr res = str::DupTemp(Str(ext.s + 1, len(ext) - 1));
    str::ToUpperInPlace(res);
    return res;
}

// file name · format · file size · pages · what the document has
static TempStr PageInfoBarLeftTemp(DocController* ctrl) {
    Str path = ctrl->GetFilePath();
    DisplayModel* dm = ctrl->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    str::Builder out;
    AppendBarPart(out, path::GetBaseNameTemp(path));
    AppendBarPart(out, FileFormatNameTemp(ctrl, engine));
    bool isDir = engine && engine->kind == kindEngineImageDir;
    // Read Mode has no file
    bool hasFile = len(path) > 0 && !isDir;
    i64 size = hasFile ? file::GetSize(path) : -1;
    if (size >= 0) {
        AppendBarPart(out, str::FormatSizeShortTemp(size));
    }
    if (!engine) {
        return ToStrTemp(out);
    }

    bool isImage = engine->kind == kindEngineImage;
    bool isComic = IsEngineImages(engine) && !isImage;
    bool isEbook = ShowChapterUi(ctrl) || engine->kind == kindEngineEpub || engine->kind == kindEngineFb2 ||
                   engine->kind == kindEngineMobi || engine->kind == kindEnginePdb;
    if (!isImage && !isEbook) {
        AppendBarPart(out, fmt(Tr("%d pages").s, engine->PageCount()));
    }
    if (engine->kind == kindEngineMupdf) {
        if (EngineMupdfIsEncrypted(engine)) {
            AppendBarPart(out, Tr("Encrypted"));
        }
        if (EngineMupdfCountSignedSignatures(engine) > 0) {
            AppendBarPart(out, Tr("Signed"));
        }
        if (EngineMupdfHasLayers(engine)) {
            AppendBarPart(out, Tr("Has layers"));
        }
    }
    if (isEbook || isComic) {
        AppendBarPart(out, engine->GetPropertyTemp(DocProp::Title));
        AppendBarPart(out, engine->GetPropertyTemp(DocProp::Author));
    }
    if (isImage) {
        AppendBarPart(out, engine->GetPropertyTemp(DocProp::CameraModel));
        AppendBarPart(out, engine->GetPropertyTemp(DocProp::DateOriginal));
    }
    return ToStrTemp(out);
}

// "4032 × 3024 px"
static TempStr PixelSizeTemp(RectF box) {
    int w = (int)lroundf(box.dx);
    int h = (int)lroundf(box.dy);
    if (w <= 0 || h <= 0) {
        return {};
    }
    return fmt("%d \xC3\x97 %d px", w, h);
}

// page · page size · rotation · zoom, or what an image / comic page is
static TempStr PageInfoBarRightTemp(MainWindow* win) {
    DocController* ctrl = win->ctrl;
    if (IsBrowserDocController(ctrl)) {
        return {};
    }
    DisplayModel* dm = ctrl->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    int pageNo = ctrl->CurrentPageNo();
    int nPages = ctrl->PageCount();
    int percentRead = (pageNo * 100) / std::max(nPages, 1);
    str::Builder out;
    bool isImage = engine && engine->kind == kindEngineImage;

    if (isImage) {
        // a single image: its pixels and, when it says, its print size
        AppendBarPart(out, PixelSizeTemp(engine->PageMediabox(pageNo)));
        float dpi = engine->fileDPI;
        if (dpi > 0.5f && fabsf(dpi - 96.0f) > 0.5f) {
            AppendBarPart(out, fmt("%.0f DPI", dpi));
            RectF box = engine->PageMediabox(pageNo);
            AppendBarPart(out, FormatSizeInLocaleUnitTemp(SizeF{box.dx / dpi, box.dy / dpi}));
        }
        if (nPages > 1) {
            AppendBarPart(out, fmt(Tr("Frame %d / %d").s, pageNo, nPages));
        }
    } else if (ShowChapterUi(ctrl)) {
        Location loc = ctrl->LocationFromPageNo(pageNo);
        AppendBarPart(out, fmt(Tr("Chapter %d / %d").s, loc.chapter, ctrl->ChapterCount()));
        AppendBarPart(out, fmt(Tr("Page %d / %d").s, loc.page, ctrl->ChapterPageCount(loc.chapter)));
        AppendBarPart(out, RtlPercentagesTemp(fmt("%d%%", percentRead)));
    } else {
        TempStr label = ctrl->HasPageLabels() ? ctrl->GetPageLabelTemp(pageNo) : TempStr{};
        if (len(label) > 0 && !str::Eq(label, fmt("%d", pageNo))) {
            AppendBarPart(out,
                          RtlPercentagesTemp(fmt(Tr("Page %s (%d / %d, %d%%)").s, label, pageNo, nPages, percentRead)));
        } else {
            AppendBarPart(out, RtlPercentagesTemp(fmt(Tr("Page %d / %d (%d%%)").s, pageNo, nPages, percentRead)));
        }
    }

    if (engine && IsEngineImages(engine) && !isImage) {
        // comic / image folder: each visible image's name, pixels and bytes
        int pages[kMaxPageColumns];
        int nShow = CollectPageInfoPages(ctrl, pageNo, pages);
        for (int i = 0; i < nShow; i++) {
            TempStr imgName{};
            i64 imgSize = -1;
            if (!EngineImagesGetPageFileInfo(engine, pages[i], &imgName, &imgSize)) {
                continue;
            }
            AppendBarPart(out, imgName);
            AppendBarPart(out, PixelSizeTemp(engine->PageMediabox(pages[i])));
            if (imgSize >= 0) {
                AppendBarPart(out, str::FormatSizeShortTemp(imgSize));
            }
        }
    } else if (engine && !isImage && !ShowChapterUi(ctrl)) {
        AppendBarPart(out, FormatPageSizeShortTemp(engine, pageNo, dm->GetRotation()));
        int djvuDpi = EngineDjvuDecPageDpi(engine, pageNo);
        if (djvuDpi > 0) {
            RectF box = engine->PageMediabox(pageNo);
            float scale = (float)djvuDpi / engine->fileDPI;
            AppendBarPart(out, PixelSizeTemp(RectF(0, 0, box.dx * scale, box.dy * scale)));
            AppendBarPart(out, fmt("%d DPI", djvuDpi));
        }
        int rotation = dm->GetRotation();
        if (rotation != 0) {
            AppendBarPart(out, fmt(Tr("Rotated %d\xC2\xB0").s, rotation));
        }
    }
    AppendBarPart(out, BuildZoomString(ctrl->GetZoomVirtual()));
    return ToStrTemp(out);
}

// the bar's two halves: the file on the left, the current page on the right
void PageInfoBarTextTemp(MainWindow* win, TempStr* leftOut, TempStr* rightOut) {
    *leftOut = {};
    *rightOut = {};
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return;
    }
    DocController* ctrl = win->ctrl;
    PageInfoBarFileCache& c = gPageInfoBarCache;
    if (c.ctrl != ctrl || !str::Eq(c.path, ctrl->GetFilePath())) {
        c.ctrl = ctrl;
        str::ReplaceWithCopy(&c.path, ctrl->GetFilePath());
        str::ReplaceWithCopy(&c.left, PageInfoBarLeftTemp(ctrl));
    }
    *leftOut = str::DupTemp(c.left);
    *rightOut = PageInfoBarRightTemp(win);
}

// Markdown and HTML both render in the WebView2 browser view via MarkdownModel,
// each gated by its own UseFixedPageUI opt-out (fall back to MuPDF/ebook engines).
bool ShouldUseBrowserView(FileType kind) {
    if (MarkdownModel::IsHtmlFileType(kind)) {
        return !gSettings->htmlUI.useFixedPageUI;
    }
    if (MarkdownModel::IsSupportedFileType(kind)) {
        return !gSettings->markdownUI.useFixedPageUI;
    }
    return false;
}

// html shown in the browser view gets its thumbnail from a picture of the page
// (SetThumbnailFromImage): MuPDF lays html out differently and drops images
static bool IsBrowserCapturedThumbnail(Str path) {
    FileType kind = GuessFileTypeFromName(path);
    return MarkdownModel::IsHtmlFileType(kind) && ShouldUseBrowserView(kind);
}

bool showTocByDefault(Str path, EngineBase* engine) {
    if (gSettings->alwaysShowSidebar) {
        return true;
    }
    if (!gSettings->showToc) {
        return false;
    }
    // comic book bookmarks are usually just the list of files: only show
    // ones from ComicInfo.xml (#6244)
    FileType kind = GuessFileTypeFromName(path);
    if (!IsEngineCbxSupportedFileType(kind)) {
        return true;
    }
    return EngineCbxHasComicInfoToc(engine);
}

bool IsEbookFileType(FileType ft) {
    return ft == FileType::Epub || ft == FileType::Mobi || ft == FileType::Fb2 || ft == FileType::Fb2z ||
           ft == FileType::PalmDoc || ft == FileType::HTML || ft == FileType::Txt || ft == FileType::Lit ||
           ft == FileType::Rtf;
}

// Per-type DefaultDisplayMode (empty = inherit the global DefaultDisplayMode).
// Used only on first open when there is no remembered FileState (issue #2588).
DisplayMode DisplayModeForNewDocument(Str path, EngineBase* engine) {
    DisplayMode dm = gSettings->defaultDisplayModeEnum;
    Str modeStr;
    Kind k = engine ? engine->kind : nullptr;
    if (k == kindEngineComicBooks || k == kindEngineImageDir ||
        (path && IsEngineCbxSupportedFileType(GuessFileTypeFromName(path, true)))) {
        modeStr = gSettings->comicBookUI.defaultDisplayMode;
    } else if (k == kindEngineEpub || k == kindEngineFb2 || k == kindEngineMobi || k == kindEnginePdb ||
               k == kindEngineHtml || (path && IsEbookFileType(GuessFileTypeFromName(path, true)))) {
        modeStr = gSettings->eBookUI.defaultDisplayMode;
    }
    if (modeStr) {
        return DisplayModeFromString(modeStr, dm);
    }
    return dm;
}

// First open only: ComicBookUI.DefaultZoom when set (issue #5946). Empty
// keeps fit page, the historical comic default — not the global DefaultZoom.
// Remembered FileState wins.
float ZoomForNewDocument(Str path, EngineBase* engine, float fallback) {
    Kind k = engine ? engine->kind : nullptr;
    if (k == kindEngineComicBooks || (path && IsEngineCbxSupportedFileType(GuessFileTypeFromName(path, true)))) {
        float z = gSettings->comicBookUI.defaultZoomFloat;
        if (z != 0) {
            return z;
        }
        return kZoomFitPage;
    }
    return fallback;
}

void AutoReloadResetFileState(WindowTab* tab) {
    tab->autoReloadSize = -1;
    tab->autoReloadModTime = {};
    tab->autoReloadStartMs = 0;
}

// We are about to write the tab's file: skip the auto-reload that causes.
void BeginOwnSave(WindowTab* tab) {
    tab->ignoreNextAutoReload = true;
    tab->ownSaveSize = -1;
    tab->ownSaveModTime = {};
}

// Our write is done. Call before reloading the document: a change made by
// another program from here on is then either loaded by that reload or noticed.
void EndOwnSave(WindowTab* tab) {
    tab->ignoreNextAutoReload = true;
    tab->ownSaveSize = file::GetSize(tab->filePath);
    tab->ownSaveModTime = file::GetModificationTime(tab->filePath);
}

static bool FileChangedSinceOwnSave(WindowTab* tab) {
    if (tab->ownSaveSize < 0) {
        return false;
    }
    return file::GetSize(tab->filePath) != tab->ownSaveSize ||
           !FileTimeEq(file::GetModificationTime(tab->filePath), tab->ownSaveModTime);
}

TempStr FormatCursorPositionTemp(EngineBase* engine, PointF pt, MeasurementUnit unit) {
    pt.x = std::max(pt.x, 0.0f);
    pt.y = std::max(pt.y, 0.0f);
    pt.x /= engine->fileDPI;
    pt.y /= engine->fileDPI;

    // for MeasurementUnit::in
    float factor = 1;
    Str unitName = StrL("in");
    if (unit == MeasurementUnit::pt) {
        factor = 72;
        unitName = StrL("pt");
    } else if (unit == MeasurementUnit::mm) {
        factor = 25.4f;
        unitName = StrL("mm");
    }

    TempStr xPos = str::FormatFloatWithThousandSepTemp((double)pt.x * (double)factor);
    TempStr yPos = str::FormatFloatWithThousandSepTemp((double)pt.y * (double)factor);
    if (unit != MeasurementUnit::in) {
        // use similar precision for all units
        if (xPos.len >= 2 && str::IsDigit(xPos.s[xPos.len - 2])) {
            xPos.len--;
        }
        if (yPos.len >= 2 && str::IsDigit(yPos.s[yPos.len - 2])) {
            yPos.len--;
        }
    }
    return fmt("%s x %s %s", xPos, yPos, unitName);
}

SavedAnnotSel CaptureSelectedAnnotation(WindowTab* tab) {
    SavedAnnotSel key;
    Annotation* a = tab ? tab->selectedAnnotation : nullptr;
    if (!a) {
        return key;
    }
    key.valid = true;
    key.pageNo = a->pageNo;
    key.type = a->type;
    key.bounds = a->bounds;
    return key;
}

Annotation* FindMatchingAnnotation(WindowTab* tab, const SavedAnnotSel& key) {
    if (!key.valid || !tab) {
        return nullptr;
    }
    EngineBase* engine = tab->GetEngine();
    if (!engine) {
        return nullptr;
    }
    Vec<Annotation*> annots;
    EngineGetAnnotations(engine, annots);
    for (Annotation* a : annots) {
        if (a->pageNo == key.pageNo && a->type == key.type && a->bounds == key.bounds) {
            return a;
        }
    }
    return nullptr;
}

// Returns the current engine only after proving that tab still belongs to a live window.
// Modal UI can dispatch messages that close the tab or replace its engine.
EngineBase* GetLiveTabEngine(WindowTab* tab, MainWindow** winOut) {
    if (winOut) {
        *winOut = nullptr;
    }
    MainWindow* win = FindMainWindowByTab(tab);
    if (!win) {
        return nullptr;
    }
    DisplayModel* dm = tab->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine && winOut) {
        *winOut = win;
    }
    return engine;
}

// After a message pump, a nested DDE CloseAllTabs / CloseWindow may have
// already removed this tab. GetTabIdx does not dereference `tab`, so a freed
// pointer just comes back as -1. Do not delete it again.
bool TabStillInWindow(MainWindow* win, WindowTab* tab) {
    return IsMainWindowValid(win) && !win->isBeingClosed && win->GetTabIdx(tab) >= 0;
}

// returns false if no filter has been appended
bool AppendFileFilterForDoc(DocController* ctrl, str::Builder& fileFilter) {
    Kind type = nullptr;
    if (ctrl->AsFixed()) {
        type = ctrl->AsFixed()->engineType;
    } else if (ctrl->AsChm()) {
        type = kindEngineChm;
    }
    // markdown has no engine kind; it falls through to the default filter below.
    // Prefer GetDefaultFileExt() where it distinguishes formats (xps, epub, …);
    // fall back to engine kind for the rest.
    auto ext = ctrl->GetDefaultFileExt();
    if (str::EqI(ext, StrL(".xps"))) {
        fileFilter.Append(Tr("XPS documents"));
    } else if (str::EqI(ext, StrL(".docx")) || str::EqI(ext, StrL(".doc")) || str::EqI(ext, StrL(".wps"))) {
        fileFilter.Append(Tr("Word documents"));
    } else if (str::EqI(ext, StrL(".xlsx"))) {
        fileFilter.Append(Tr("Excel workbooks"));
    } else if (str::EqI(ext, StrL(".pptx")) || str::EqI(ext, StrL(".ppt")) || str::EqI(ext, StrL(".dps"))) {
        fileFilter.Append(Tr("PowerPoint presentations"));
    } else if (str::EqI(ext, StrL(".hwpx"))) {
        fileFilter.Append(Tr("Hancom Word documents"));
    } else if (str::EqI(ext, StrL(".epub"))) { // NOLINT(bugprone-branch-clone): see kindEngineEpub below
        // .epub can be handled by kindEngineMupdf
        fileFilter.Append(Tr("EPUB ebooks"));
    } else if (type == kindEngineDjVu) {
        fileFilter.Append(Tr("DjVu documents"));
    } else if (type == kindEngineComicBooks) {
        fileFilter.Append(Tr("Comic books"));
    } else if (type == kindEngineImage) {
        Str imgDefExt = ctrl->GetDefaultFileExt();
        if (len(imgDefExt) > 0 && imgDefExt.s[0] == '.') {
            imgDefExt = Str(imgDefExt.s + 1, imgDefExt.len - 1);
        }
        fileFilter.Append(fmt(Tr("Image files (*.%s)").s, imgDefExt));
    } else if (type == kindEngineImageDir) {
        return false; // only show "All files"
    } else if (type == kindEnginePostScript || type == kindEngineDvi || type == kindEngineCaj) {
        // also offer the PDF the converter produced (SaveFileAs writes it)
        if (type == kindEngineCaj) {
            fileFilter.Append(Tr("CAJ documents"));
        } else if (type == kindEngineDvi) {
            fileFilter.Append(Tr("DVI documents"));
        } else {
            fileFilter.Append(Tr("PostScript documents"));
        }
        fileFilter.Append(fmt("\1*%s\1", ctrl->GetDefaultFileExt()));
        fileFilter.Append(Tr("PDF documents"));
        fileFilter.Append(StrL("\1*.pdf\1"));
        return false;
    } else if (type == kindEngineChm) {
        fileFilter.Append(Tr("CHM documents"));
    } else if (type == kindEngineEpub) {
        fileFilter.Append(Tr("EPUB ebooks"));
    } else if (type == kindEngineMobi) {
        fileFilter.Append(Tr("Mobi documents"));
    } else if (type == kindEngineFb2) {
        fileFilter.Append(Tr("FictionBook documents"));
    } else if (type == kindEnginePdb) {
        fileFilter.Append(Tr("PalmDoc documents"));
    } else {
        fileFilter.Append(Tr("PDF documents"));
    }
    return true;
}

// FilePicker: empty/os = Windows dialog; sumatrapdf = Navigate Files in Folder.
bool FilePickerIsSumatraPDF() {
    return gSettings && str::EqI(gSettings->filePicker, StrL("sumatrapdf"));
}

// move to the recycle bin and forget it in the file history / thumbnail cache
void DeleteFileFromDiskAndHistory(Str path) {
    file::DeleteFileToTrash(path);
    DeleteThumbnailForFile(path);
    FileState* fs = FileHistoryFindByPath(path);
    if (fs) {
        FileHistoryRemove(fs);
        DeleteFileState(fs);
    }
    ScheduleSaveSettings();
}

bool IsOpenableNextPrevFile(Str path) {
    FileType kind = GuessFileTypeFromName(path, true);
    return IsSupportedFileType(kind, true);
}

// File history is UI-thread only, so snapshot paths in this dir before the
// worker runs and merge them there (unsupported types the user has opened).
void CollectHistoryFilesInDir(Str dir, StrVec& out) {
    Vec<FileState*>* states = FileHistoryStates();
    if (!states) {
        return;
    }
    for (FileState* fs : *states) {
        if (!fs || len(fs->filePath) == 0) {
            continue;
        }
        TempStr d = path::GetDirTemp(fs->filePath);
        if (!str::EqI(d, dir)) {
            continue;
        }
        // DirIter already keeps openable names; only extra is unsupported
        // types the user has opened (so we don't Contains() each history
        // path against tens of thousands of listed files).
        if (IsOpenableNextPrevFile(fs->filePath)) {
            continue;
        }
        out.Append(fs->filePath);
    }
}

PendingNextPrevNav* gPendingNextPrevNav = nullptr;

void ClearPendingNextPrevNav() {
    delete gPendingNextPrevNav;
    gPendingNextPrevNav = nullptr;
}

// next / prev file asked for while the folder scan runs: done when it ends
void DeferNextPrevNav(MainWindow* win, WindowTab* tab, bool forward, Str pathToDelete) {
    ClearPendingNextPrevNav();
    auto* p = new PendingNextPrevNav;
    p->win = win;
    p->tab = tab;
    p->forward = forward;
    p->path = str::Dup(tab->filePath);
    p->pathToDelete = str::Dup(pathToDelete);
    gPendingNextPrevNav = p;
}

// the scan ended: navigate, unless the user moved to another tab or document
// meanwhile, which the request no longer applies to
void ReplayPendingNextPrevNav() {
    PendingNextPrevNav* p = gPendingNextPrevNav;
    if (!p) {
        return;
    }
    gPendingNextPrevNav = nullptr;
    AutoDelete delP(p);
    MainWindow* win = p->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (tab != p->tab || win->IsCurrentTabAbout() || !str::Eq(tab->filePath, p->path)) {
        return;
    }
    OpenNextPrevFileInFolder(win, p->forward, p->pathToDelete);
}

bool IsAtDocumentBottom(MainWindow* win) {
    DocController* ctrl = win->ctrl;
    if (!ctrl) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        return dm->IsAtDocumentEnd();
    }
    // CHM / Markdown render in a browser control that scrolls itself, so we
    // can't tell how far down it is. Comparing page numbers instead said "at
    // the end" for a document the user had barely started reading, which put
    // the open-next-file tip on screen on the first scroll down.
    return false;
}

void OnNextFileHintClosed(NotificationClosedEvent* ev) {
    RemoveNotification(ev->wnd);
    if (ev->reason != NotifCloseReason::User) {
        return;
    }
    gSettings->showFileNavigateHint = false;
    ScheduleSaveSettings();
}

void ToggleMangaMode(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    dm->SetDisplayR2L(!dm->GetDisplayR2L());
    ScrollState state = dm->GetScrollState();
    dm->Relayout(dm->GetZoomVirtual(), dm->GetRotation());
    dm->SetScrollState(state);
}

// CmdToggleFacingStepOne (#6487): turning it on in single page or continuous
// view switches to Facing (or Book View), where it applies
void ToggleFacingStepOne(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    bool enable = !dm->GetFacingStepOne();
    dm->SetFacingStepOne(enable);
    DisplayMode mode = dm->GetDisplayMode();
    if (!enable || (!IsSingle(mode) && !IsContinuous(mode))) {
        return;
    }
    SwitchToDisplayMode(win, IsBookView(mode) ? DisplayMode::BookView : DisplayMode::Facing);
}

// The checked layout and the name reported after toggling Automatic Columns.
int PageLayoutCommand(DisplayMode mode, DisplayModel* dm) {
    if (IsSingle(mode)) {
        return CmdSinglePageView;
    }
    if (IsBookView(mode)) {
        return CmdBookView;
    }
    if (!IsFacing(mode)) {
        return 0;
    }
    if (dm && dm->UsesAutomaticColumns()) {
        return CmdToggleAutomaticColumns;
    }
    int columns = dm ? dm->GetLayoutColumns() : 2;
    return columns > 2 ? CmdSetColumns : CmdFacingView;
}

// The display mode and columns, applied together so the page being read stays.
// Single page and book view use fixed defaults, not multi-column state.
void SwitchPageLayout(MainWindow* win, DisplayMode mode, int columns, bool automatic) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (DisplayModel* dm = win->AsFixed()) {
        bool facing = IsFacing(mode);
        dm->SetPageLayout(mode, facing ? columns : 0, facing && automatic);
    } else {
        win->ctrl->SetDisplayMode(mode);
    }
#if !defined(SUMATRA_NG)
    UpdateToolbarState(win);
#else
    if (WindowTab* tab = win->CurrentTab()) {
        tab->prevZoomVirtual = kInvalidZoom;
    }
#endif
}

void SwitchToDisplayMode(MainWindow* win, DisplayMode displayMode, bool keepContinuous) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (DisplayModel* dm = win->AsFixed()) {
        DisplayMode mode = dm->ResolveDisplayMode(displayMode, keepContinuous);
        SwitchPageLayout(win, mode, dm->GetColumns(), dm->GetAutomaticColumns());
        return;
    }
    win->ctrl->SetDisplayMode(displayMode, keepContinuous);
#if !defined(SUMATRA_NG)
    UpdateToolbarState(win);
#else
    if (WindowTab* tab = win->CurrentTab()) {
        tab->prevZoomVirtual = kInvalidZoom;
    }
#endif
}

// View / Columns: 1 maps to single page, 2 to facing and 3..kMaxPageColumns
// to a multi-column facing layout. Fixed columns turn automatic layout off.
void SetPageColumns(MainWindow* win, int columns) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    columns = limitValue(columns, 1, kMaxPageColumns);
    DisplayMode mode = LayoutDisplayMode(columns, false, IsContinuous(dm->GetDisplayMode()));
    SwitchPageLayout(win, mode, columns > 2 ? columns : 0, false);
}

// Automatic Columns: as many pages side by side as fit in the window at the
// current zoom. It needs a facing / multi-column layout, so single page and
// book view switch to facing.
void ToggleAutomaticColumns(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    if (dm->UsesAutomaticColumns()) {
        SwitchPageLayout(win, dm->GetDisplayMode(), dm->GetColumns(), false);
        return;
    }
    KeepZoomForAutomaticColumns(win);
    DisplayMode mode = LayoutDisplayMode(2, false, IsContinuous(dm->GetDisplayMode()));
    SwitchPageLayout(win, mode, dm->GetColumns(), true);
}

static Kind kNotifWordCount = "notifWordCount";
constexpr int kWordCountResultTimeoutMs = 10 * 1000;
constexpr int kWordCountProgressMs = 200;

// bumped to cancel a running whole-document count
static AtomicInt gWordCountGen = 0;

struct WordCountProgress {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    int gen = 0;
    int pagesDone = 0;
    int pageCount = 0;
    WordCount wc;
};

struct WordCountThreadData {
    WordCountProgress progress;
    EngineBase* engine = nullptr;
};

static TempStr WordCountMsgTemp(const WordCount& wc) {
    return fmt(Tr("Words: %d, characters (no spaces): %d").s, wc.words, wc.chars);
}

static void OnWordCountProgress(WordCountProgress* p) {
    bool valid = AtomicIntGet(&gWordCountGen) == p->gen && IsMainWindowValid(p->win) && IsWindowTabValid(p->tab);
    NotificationWnd* wnd = valid ? GetNotificationForGroup(p->win, kNotifWordCount) : nullptr;
    if (!wnd) {
        delete p;
        return;
    }
    if (p->pagesDone < p->pageCount) {
        int perc = CalcPerc(p->pagesDone, p->pageCount);
        TempStr msg = fmt(Tr("Counting words: page %d of %d...").s, p->pagesDone, p->pageCount);
        UpdateNotificationProgress(wnd, msg, perc);
    } else {
        NotificationUpdateMessage(wnd, WordCountMsgTemp(p->wc), kWordCountResultTimeoutMs);
    }
    delete p;
}

static void PostWordCountProgress(const WordCountProgress& p) {
    auto copy = new WordCountProgress(p);
    uitask::Post(MkFunc0(OnWordCountProgress, copy), "WordCountProgress");
}

static void WordCountThread(WordCountThreadData* d) {
    WordCountProgress& p = d->progress;
    auto lastPost = TimeGet();
    for (int pageNo = 1; pageNo <= p.pageCount; pageNo++) {
        if (AtomicIntGet(&gWordCountGen) != p.gen) {
            break;
        }
        CountWords(d->engine->GetTextForPage(pageNo), p.wc);
        p.pagesDone = pageNo;
        bool isLast = pageNo == p.pageCount;
        if (isLast || TimeSinceInMs(lastPost) >= kWordCountProgressMs) {
            PostWordCountProgress(p);
            lastPost = TimeGet();
        }
    }
    d->engine->ReleaseTextExtractionThreadContext();
    d->engine->Release();
    delete d;
    AtomicIntDec(&gDangerousThreadCount);
}

static void OnWordCountNotifClosed(NotificationClosedEvent* ev) {
    AtomicIntInc(&gWordCountGen);
    RemoveNotification(ev->wnd);
}

// CmdShowSelectedText (#6496): the selection's text exactly as the document
// has it, to check its text layer without pasting it somewhere. In a text
// window, not a notification: a page of it scrolls, and a part of it can be
// selected and copied (#6668)
void ShowSelectedText(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    bool isTextOnly = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
    if (len(text) == 0) {
        return;
    }
    ShowSelectedTextWindow(win, TrN("Selected Text"), text);
}

// the word count notification's text, for tests
TempStr WordCountNotifMsgTemp(MainWindow* win) {
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifWordCount);
    return wnd ? NotificationGetMessageTemp(wnd) : TempStr{};
}

// CmdCountWords (#6489): counts the text selection or, without one, the whole
// document on a thread, showing progress in the notification
void CountWordsInDoc(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    if (!dm || !tab) {
        return;
    }
    RemoveNotificationsForGroup(win, kNotifWordCount);

    NotificationCreateArgs args;
    args.win = win;
    args.tab = tab;
    args.groupId = kNotifWordCount;

    bool isTextOnly = false;
    TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
    if (len(selText) > 0) {
        WordCount wc;
        CountWords(selText, wc);
        args.timeoutMs = kWordCountResultTimeoutMs;
        args.msg = fmt("%s %s", Tr("Selection:"), WordCountMsgTemp(wc));
        ShowNotification(args);
        return;
    }

    EngineBase* engine = dm->GetEngine();
    auto d = new WordCountThreadData();
    d->engine = engine;
    d->progress.win = win;
    d->progress.tab = tab;
    d->progress.gen = AtomicIntInc(&gWordCountGen);
    d->progress.pageCount = engine->PageCount();

    args.msg = Tr("Counting words...");
    args.onClosed = MkFunc1Void(OnWordCountNotifClosed);
    ShowNotification(args);

    engine->AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto fn = MkFunc0<WordCountThreadData>(WordCountThread, d);
    ThreadHandle thread = StartThread(fn, StrL("WordCount"));
    if (thread) {
        SafeCloseThreadHandle(&thread);
        return;
    }
    AtomicIntDec(&gDangerousThreadCount);
    engine->Release();
    delete d;
    RemoveNotificationsForGroup(win, kNotifWordCount);
}

// CmdToggleMirror (#6221)
void ToggleMirror(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    dm->SetMirror(!dm->GetMirror());
    win->RedrawAll(true);
}

// ComicBookUI.AutoRotateWidePages, see DisplayModel::PageRotation
void ToggleAutoRotateWidePages() {
    gSettings->comicBookUI.autoRotateWidePages = !gSettings->comicBookUI.autoRotateWidePages;
    for (MainWindow* win : gWindows) {
        DisplayModel* dm = win->AsFixed();
        if (!dm || !dm->GetEngine() || dm->GetEngine()->kind != kindEngineComicBooks) {
            continue;
        }
        ScrollState state = dm->GetScrollState();
        dm->Relayout(dm->GetZoomVirtual(), dm->GetRotation());
        dm->SetScrollState(state);
    }
    ScheduleSaveSettings();
}

void OnMenuZoom(MainWindow* win, int menuId) {
    if (!win->IsDocLoaded()) {
        return;
    }

    float zoom = ZoomMenuItemToZoom(menuId);
    SmartZoom(win, zoom, nullptr, true);
}

void TogglePresentationMode(MainWindow* win) {
    // only DisplayModel currently supports an actual presentation mode
    ToggleFullScreen(win, win->AsFixed() != nullptr);
}

// make sure that idx falls within <0, max-1> inclusive range
// negative numbers wrap from the end
int wrapIdx(int idx, int max) {
    if (max <= 0) {
        return 0;
    }
    int r = idx % max;
    return r < 0 ? r + max : r;
}

// first entry is value in gLangCodes, second is ISO 639 lang code
// I made it manually by looking at trans_lang.go and
// https://en.wikipedia.org/wiki/List_of_ISO_639_language_codes
// but not fully and it might be incorrect anyway wrt. to other translation websites
static const char* gLangsMap = "am\0hy\0by\0be\0ca-xv\0ca\0cz\0cs\0kr\0ko\0vn\0vi\0cn\0zh-CN\0tw\0zh-TW\0";

TempStr GetISO639LangCodeFromLangTemp(Str lang) {
    int idx = SeqStrIndex(gLangsMap, lang);
    if (idx < 0 || idx % 2 != 0) {
        return lang;
    }
    return SeqStrByIndex(gLangsMap, idx + 1);
}

static void AppendLayoutFloats(str::Builder& b, Vec<float>* vals) {
    if (!vals) {
        return;
    }
    for (float v : *vals) {
        b.Append(fmt("%g,", v));
    }
}

// font, page size, spacing and CSS: what a reload has to re-paginate
Str EbookLayoutSnapshot() {
    str::Builder b;
    if (!gSettings) {
        return b.TakeStr();
    }
    b.Append(fmt("dpi=%d\n", gSettings->customScreenDPI));
    EBookUI* g = &gSettings->eBookUI;
    b.Append(fmt("g|%s|%g|%g|%g|%d|%g|", g->fontName, g->fontSize, g->layoutDx, g->layoutDy,
                 g->ignoreDocumentCSS ? 1 : 0, g->lineSpacing));
    AppendLayoutFloats(b, g->margin);
    b.Append(fmt("|%s\n", g->customCSS));
    if (gSettings->fileStates) {
        for (FileState* fs : *gSettings->fileStates) {
            FileEBookUI* f = fs->eBookUI;
            if (!f) {
                continue;
            }
            b.Append(fmt("f|%s|%s|%g|%g|%g|%s|%g|", fs->filePath, f->fontName, f->fontSize, f->layoutDx, f->layoutDy,
                         f->ignoreDocumentCSS, f->lineSpacing));
            AppendLayoutFloats(b, f->margin);
            b.Append(fmt("|%s\n", f->customCSS));
        }
    }
    return b.TakeStr();
}

// reflowable docs, and anything with chapters (MOBI): their page count follows
// the ebook font / page size / CSS
static bool LayoutFollowsEbookSettings(EngineBase* engine) {
    if (!engine) {
        return false;
    }
    FileType kind = GuessFileTypeFromName(engine->FilePath(), true);
    if (kind == FileType::Markdown || kind == FileType::HTML) {
        return false;
    }
    if (engine->isReflowable || engine->HasChapters()) {
        return true;
    }
    Kind k = engine->kind;
    return k == kindEngineMobi || k == kindEngineFb2 || k == kindEnginePdb || k == kindEngineEpub;
}

void ReloadEbookLayoutDocs() {
    for (MainWindow* w : gWindows) {
        Vec<WindowTab*> tabs;
        for (WindowTab* tab : w->Tabs()) {
            VecAppend(tabs, tab);
        }
        for (WindowTab* tab : tabs) {
            DisplayModel* dm = tab->AsFixed();
            EngineBase* engine = dm ? dm->GetEngine() : nullptr;
            if (!LayoutFollowsEbookSettings(engine)) {
                continue;
            }
            if (IsCurrentTab(w, tab)) {
                ReloadDocument(w, false);
            } else {
                tab->reloadOnFocus = true;
            }
        }
    }
}

static Str WebDocLayoutSnapshot(FileType kind) {
    WebDocStyle style = GetWebDocStyle(kind);
    bool fixed = kind == FileType::Markdown ? gSettings->markdownUI.useFixedPageUI : gSettings->htmlUI.useFixedPageUI;
    return str::Dup(fmt("%d|%d|%g|%g|%d|%d|%s", gSettings->customScreenDPI, (int)fixed, style.fontSize,
                        style.lineSpacing, style.maxContentWidth, (int)style.preserveLineBreaks, style.fontName));
}

void ReloadWebDocLayouts(Str beforeMarkdown, Str beforeHtml) {
    Str markdown = WebDocLayoutSnapshot(FileType::Markdown);
    Str html = WebDocLayoutSnapshot(FileType::HTML);
    bool changedMarkdown = !str::Eq(beforeMarkdown, markdown);
    bool changedHtml = !str::Eq(beforeHtml, html);
    str::Free(beforeMarkdown);
    str::Free(beforeHtml);
    str::Free(markdown);
    str::Free(html);
    if (!changedMarkdown && !changedHtml) {
        return;
    }

    for (MainWindow* win : gWindows) {
        bool reloadCurrent = false;
        for (WindowTab* tab : win->Tabs()) {
            FileType kind = GuessFileTypeFromName(tab->filePath, true);
            if ((kind == FileType::Markdown && changedMarkdown) || (kind == FileType::HTML && changedHtml)) {
                if (IsCurrentTab(win, tab)) {
                    reloadCurrent = true;
                } else {
                    tab->reloadOnFocus = true;
                }
            }
        }
        if (reloadCurrent) {
            ReloadDocument(win, false);
        }
    }
}

// a -zoom value the cmd-line parser understands: a fit mode name or a percentage
TempStr ZoomArgTemp(DocController* ctrl) {
    float zoom = ctrl->GetZoomVirtual();
    if (kZoomFitPage == zoom) {
        return StrL("fit page");
    }
    if (kZoomFitWidth == zoom) {
        return StrL("fit width");
    }
    if (kZoomFitHeight == zoom) {
        return StrL("fit height");
    }
    if (kZoomFitContent == zoom) {
        return StrL("fit content");
    }
    if (kZoomFitVisible == zoom) {
        return StrL("fit visible");
    }
    return fmt("%g%%", ctrl->GetZoomVirtual(true));
}

static const char* kHelpThemeValues[] = {"app", "light", "dark"};

// HelpTheme setting, "app" unless it holds one of the known values
static Str HelpThemePref() {
    for (const char* v : kHelpThemeValues) {
        if (str::EqI(gSettings->helpTheme, Str(v))) {
            return Str(v);
        }
    }
    return StrL("app");
}

// theme.js reports a click on the manual's switch via
// window.__sumatra__.notify("manualTheme", "<system|light|dark>")
void ManualOnJsNotify(void*, Str method, Str paramsJson) {
    if (!str::Eq(method, StrL("manualTheme"))) {
        return;
    }
    // params is a JSON array with one string, e.g. ["dark"]; "system" is what
    // theme.js calls the follow-the-app option
    Str v{};
    if (str::Contains(paramsJson, StrL("\"system\""))) {
        v = StrL("app");
    }
    for (const char* known : kHelpThemeValues) {
        if (str::Contains(paramsJson, fmt("\"%s\"", Str(known)))) {
            v = Str(known);
        }
    }
    if (len(v) == 0 || str::Eq(gSettings->helpTheme, v)) {
        return;
    }
    str::ReplaceWithCopy(&gSettings->helpTheme, v);
    ScheduleSaveSettings();
}

TempStr DocURIToLocalManualUrlTemp(Str docURI) {
    if (len(docURI) == 0) {
        docURI = Str(kManualDefaultDocURI);
    }

    Str fragment = str::SliceFromChar(docURI, '#');
    Str pathStart = docURI;
    if (len(pathStart) > 0 && pathStart.s[0] == '/') {
        pathStart = Str(pathStart.s + 1, pathStart.len - 1);
    }
    int pathLen = fragment ? (int)(fragment.s - pathStart.s) : pathStart.len;
    if (pathLen <= 0) {
        pathStart = Str(kManualDefaultDocURI + 1);
        pathLen = pathStart.len;
        fragment = {};
    }

    TempStr htmlFile = str::DupTemp(Str(pathStart.s, pathLen));
    if (!str::EndsWithI(htmlFile, StrL(".html"))) {
        htmlFile = str::JoinTemp(htmlFile, StrL(".html"));
    }

    TempStr url = str::JoinTemp(Str(kManualVirtualHost), htmlFile);
    if (fragment) {
        url = str::JoinTemp(url, fragment);
    }
    return url;
}

static void SetAnnotCreateArgsFromCommand(AnnotCreateArgs& args, CustomCommand* cmd) {
    args.copyToClipboard = GetCommandBoolArg(cmd, kCmdArgCopyToClipboard, false);
    args.setContentToSelection = GetCommandBoolArg(cmd, kCmdArgSetContent, false);

    auto* col = GetCommandArg(cmd, kCmdArgColor);
    if (col && col->colorVal.parsedOk) {
        args.col = col->colorVal;
    }

    auto* bgCol = GetCommandArg(cmd, kCmdArgBgColor);
    if (bgCol && bgCol->colorVal.parsedOk) {
        args.bgCol = bgCol->colorVal;
    }

    auto* interiorCol = GetCommandArg(cmd, kCmdArgInteriorColor);
    if (interiorCol && interiorCol->colorVal.parsedOk) {
        args.interiorCol = interiorCol->colorVal;
    }

    if (GetCommandArg(cmd, kCmdArgOpacity)) {
        args.opacity = GetCommandIntArg(cmd, kCmdArgOpacity, 100);
        setMinMax(args.opacity, 0, 100);
    }

    int textSize = GetCommandIntArg(cmd, kCmdArgTextSize, -1);
    if (textSize >= 0) {
        // set some reasonable limits
        setMinMax(textSize, 5, 128);
        args.textSize = textSize;
    }

    int borderWidth = GetCommandIntArg(cmd, kCmdArgBorderWidth, -1);
    if (borderWidth >= 0) {
        // set some reasonable limits
        setMinMax(borderWidth, 0, 128);
        args.borderWidth = borderWidth;
    }

    int quadding = QuaddingFromName(GetCommandStringArg(cmd, kCmdArgAlignment, {}));
    if (quadding >= 0) {
        args.quadding = quadding;
    }
}

int NightLightStrength() {
    auto& ui = gSettings->fixedPageUI;
    return ui.nightLight ? std::clamp(ui.nightLightStrength, 0, 100) : 0;
}

void SetAnnotCreateArgs(AnnotCreateArgs& args, CustomCommand* cmd) {
    auto& a = gSettings->annotations;
    ParsedColor* col = nullptr;
    ParsedColor* bgCol = nullptr;
    auto typ = args.annotType;
    if (typ == AnnotationType::Text) {
        col = GetParsedColor(a.textIconColor);
    } else if (typ == AnnotationType::Underline) {
        col = GetParsedColor(a.underlineColor);
    } else if (typ == AnnotationType::Highlight) {
        col = GetParsedColor(a.highlightColor);
    } else if (typ == AnnotationType::Squiggly) {
        col = GetParsedColor(a.squigglyColor);
    } else if (typ == AnnotationType::StrikeOut) {
        col = GetParsedColor(a.strikeOutColor);
    } else if (typ == AnnotationType::FreeText) {
        col = GetParsedColor(a.freeTextColor);
        bgCol = GetParsedColor(a.freeTextBackgroundColor);
        if (bgCol && bgCol->parsedOk) {
            args.bgCol = *bgCol;
        }
        args.opacity = a.freeTextOpacity;
        args.textSize = a.freeTextSize;
        args.borderWidth = a.freeTextBorderWidth;
        args.quadding = QuaddingFromName(a.freeTextAlignment);
    } else if (typ == AnnotationType::Line) {
        col = GetParsedColor(a.lineColor);
    } else if (typ == AnnotationType::PolyLine) {
        col = GetParsedColor(a.polyLineColor);
    } else if (typ == AnnotationType::Square) {
        col = GetParsedColor(a.squareColor);
    } else if (typ == AnnotationType::Circle) {
        col = GetParsedColor(a.circleColor);
    } else if (typ == AnnotationType::Polygon) {
        col = GetParsedColor(a.polygonColor);
    } else if (typ == AnnotationType::Ink) {
        col = GetParsedColor(a.inkColor);
        args.borderWidth = a.inkBorderWidth;
    } else if (typ == AnnotationType::Stamp) {
        col = GetParsedColor(a.stampColor);
    } else if (typ == AnnotationType::Caret) {
        col = GetParsedColor(a.caretColor);
    } else if (typ == AnnotationType::FileAttachment) {
        col = GetParsedColor(a.fileAttachmentColor);
    } else if (typ == AnnotationType::Redact) {
        // a redaction mark has no color to pick: it's the black box that
        // replaces the text. MuPDF's default is what we want
    } else {
        logf("SetAnnotCreateArgs: unexpected type %d for default prefs color\n", (int)typ);
        // ReportIf(true);
    }
    if (col && col->parsedOk) {
        args.col = *col;
    }

    // a command's arguments (e.g. Shift+A's "openedit", or a color) override
    // the settings; ones it doesn't give keep them (#6197). Test the arguments,
    // not `cmd->id != cmd->origId`: a colliding Shortcuts entry gets a generated
    // id even without arguments (#5869).
    if (cmd && cmd->firstArg) {
        SetAnnotCreateArgsFromCommand(args, cmd);
    }
}

// Add Comment's highlight: in CommentColor (unset: HighlightColor), unless the
// command gives a color
void SetCommentHighlightArgs(AnnotCreateArgs& args, CustomCommand* cmd) {
    args.annotType = AnnotationType::Highlight;
    SetAnnotCreateArgs(args, cmd);
    ParsedColor* col = GetParsedColor(gSettings->annotations.commentColor);
    if (col && col->parsedOk && !GetCommandArg(cmd, kCmdArgColor)) {
        args.col = *col;
    }
}

// CmdInsertTextSnippet makes a free text box, CmdInsertTextStamp a custom
// text stamp (Settings > Stamps) in the stamp's color
void SetInsertTextCreateArgs(AnnotCreateArgs& args, CustomCommand* cmd) {
    bool isStamp = cmd && cmd->origId == CmdInsertTextStamp;
    args.annotType = isStamp ? AnnotationType::Stamp : AnnotationType::FreeText;
    SetAnnotCreateArgs(args, isStamp ? nullptr : cmd);
    args.content = GetCommandStringArg(cmd, kCmdArgText, {});
    if (!isStamp) {
        return;
    }
    Str col = GetCommandStringArg(cmd, kCmdArgColor, {});
    if (!str::IsEmptyOrWhiteSpace(col)) {
        ParsedColor pc;
        ParseColor(pc, col);
        if (pc.parsedOk) {
            args.col = pc;
        }
    }
}

void TocItemToText(str::Builder& s, TocItem* item, int level) {
    while (item) {
        if (item->title) {
            for (int i = 0; i < level; i++) {
                s.AppendChar('\t');
            }
            s.Append(item->title);
            s.AppendChar('\n');
        }
        if (item->child) {
            int nextLevel = item->title ? level + 1 : level;
            TocItemToText(s, item->child, nextLevel);
        }
        item = item->next;
    }
}

// Current on/off state of a toggle command (see toggleCommands in
// cmd/gen-commands.ts). False when it doesn't apply now, e.g. a document
// setting with no document. The palette and the `state` argument use it.
bool ToggleCmdState(MainWindow* win, CustomCommand* cmd, int cmdId, bool& on) {
    if (AppToggleCmdState(win, cmdId, on)) {
        return true;
    }
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    switch (cmdId) {
        case CmdToggleFullscreen:
            on = win->IsFullScreen();
            return true;
        case CmdTogglePresentationMode:
            on = win->InPresentation();
            return true;
        case CmdToggleToolbar:
            on = win->IsFullScreen() ? FullscreenToolbarModeFromPrefs() != kToolbarHide : !ToolbarModeIsHidden();
            return true;
        case CmdToggleVerticalTabs:
            on = UseVerticalTabs();
            return true;
        case CmdToggleCaption:
            on = gSettings->showCaption;
            return true;
        case CmdToggleAIChat:
            on = AIChatGetTabPanelOpen(tab) != AIChatBackend::None;
            return true;
        case CmdToggleSidebarAutoHide:
            on = gSettings->sidebarAutoHide;
            return true;
        case CmdToggleLinks:
            on = gSettings->showLinks;
            return true;
        case CmdToggleHighlightFormFields:
            on = gSettings->highlightFormFields;
            return true;
        case CmdToggleDisableLinks:
            on = gSettings->disableLinks;
            return true;
        case CmdToggleHoverPreview:
            on = gSettings->citationHoverDelay >= 0;
            return true;
        case CmdToggleAutoRotateWidePages:
            on = gSettings->comicBookUI.autoRotateWidePages;
            return true;
        case CmdToggleGrayscale:
            on = gSettings->fixedPageUI.grayscale;
            return true;
        case CmdToggleNightLight:
            on = gSettings->fixedPageUI.nightLight;
            return true;
        case CmdToggleLineWeights:
            on = GetLineWeightLevel() > 1;
            return true;
        case CmdToggleFavoritesSort:
            on = FavoritesSortedByName();
            return true;
        case CmdToggleReadingBarInvert:
            on = gSettings->readingBar.invert;
            return true;
        case CmdToggleFilePicker:
            on = FilePickerIsSumatraPDF();
            return true;
        case CmdToggleInverseSearch:
            on = !gDisableInteractiveInverseSearch;
            return true;
        case CmdTogglePreservePdfImages:
            on = GetPreservePdfImagesInDarkMode();
            return true;
        case CmdInvertColors:
            on = GetInvertPageColors();
            return true;
        case CmdToggleKeyboardHelp:
            on = IsKeyboardHelpVisible();
            return true;
        case CmdToggleReadAloud:
            on = ReadAloudIsPlaying();
            return true;
        case CmdToggleAutoOcr:
            on = tab && tab->autoOcr;
            return dm != nullptr;
        case CmdFindToggleMatchCase:
            on = win->findMatchCase;
            return true;
        case CmdFindToggleWildcards:
            on = win->findWildcards;
            return dm != nullptr;
        case CmdFindToggleMatchWholeWord:
            on = win->findMatchWholeWord;
            return true;
        case CmdTogglePageInfo:
            on = win->pageInfoWanted;
            return true;
        case CmdTogglePageBoxes:
            on = win->showPageBoxes;
            return true;
        case CmdToggleEditPDF:
            on = win->pdfAnnotationsToolbarEnabled;
            return true;
        case CmdToggleEditContent:
            on = IsContentEditOn(win);
            return true;
        case CmdToggleKeyboardLinkFollowing:
            on = win->linkFollowActive;
            return true;
        case CmdToggleAutomaticallyScroll:
            on = ReadingAutoScrollIsOn(win);
            return true;
        case CmdToggleSplitView:
        case CmdToggleStackedSplit:
            on = SplitChecked(win, cmdId);
            return true;
        case CmdReadModeOriginal:
        case CmdReadModeTranslated:
        case CmdReadModeBilingual:
        case CmdReadModeSentenceLines:
            on = ReadDisplayChecked(win, cmdId);
            return true;
        case CmdToggleReadMode:
            on = tab && tab->IsReadMode();
            return true;
        case CmdToggleParagraphFocus:
            on = ParagraphFocusOn(win);
            return true;
        case CmdToggleReadingBar:
            on = ReadingBarIsOn(win);
            return true;
        case CmdSelectTextViaKeyboard:
            on = SelectTextWithKeyboardActive(win);
            return true;
        case CmdToggleTextSelecting:
            on = TextSelectingActive(win);
            return true;
        case CmdToggleBoolSetting: {
            bool* p = FindSettingsBoolSetting(GetCommandStringArg(cmd, kCmdArgName, {}));
            on = p && *p;
            return p != nullptr;
        }
        case CmdToggleContinuousView:
            on = win->ctrl && IsContinuous(win->ctrl->GetDisplayMode());
            return win->ctrl != nullptr;
        case CmdToggleShowAnnotations:
            on = tab && !tab->hideAnnotations;
            return tab != nullptr;
    }

    if (!dm) {
        return false;
    }
    switch (cmdId) {
        case CmdToggleMangaMode:
            on = dm->GetDisplayR2L();
            return true;
        case CmdToggleUniformPageWidth:
            on = dm->GetUniformPageWidth();
            return true;
        case CmdToggleTrimEmptyMargins:
            on = dm->GetTrimEmptyMargins();
            return true;
        case CmdToggleTrimTopBottom:
            on = dm->GetTrimTopBottom();
            return true;
        case CmdToggleTrimHeadersFooters:
            on = dm->GetTrimHeadersFooters();
            return true;
        case CmdLockSelectionRatio:
            on = win->lockSelectionRatio;
            return true;
        case CmdToggleCropPreview:
            on = dm->HasUserCrop() && dm->GetCropPreview();
            return true;
        case CmdToggleFreePan:
            on = dm->GetFreePan();
            return true;
        case CmdToggleFacingStepOne:
            on = dm->GetFacingStepOne();
            return true;
        case CmdToggleMirror:
            on = dm->GetMirror();
            return true;
        case CmdToggleReadColumns:
            on = dm->GetReadColumns();
            return true;
        case CmdToggleAutomaticColumns:
            on = dm->UsesAutomaticColumns();
            return true;
        case CmdToggleColumnsWholePage:
            on = dm->ShowsColumnsWholePage();
            return true;
        case CmdToggleEngineeringDrawingEnhance:
            on = EngineMupdfCadEnhanceActive(dm->GetEngine());
            return true;
    }
    return false;
}

// [CmdSetDocumentColorsFollowTheme smart] sets the mode without the dialog
// (#6575); toggle goes off <-> smart. False when no mode is given.
bool RunDocColorsFollowThemeCmd(CustomCommand* cmd) {
    Str mode = GetCommandStringArg(cmd, kCmdArgMode, {});
    if (len(mode) == 0) {
        return false;
    }
    DocumentColorsFollowTheme want = DocumentColorsFollowThemeFromString(mode);
    if (str::EqI(mode, StrL("toggle"))) {
        bool isOff = GetDocumentColorsFollowTheme() == DocumentColorsFollowTheme::Off;
        want = isOff ? DocumentColorsFollowTheme::Smart : DocumentColorsFollowTheme::Off;
    } else if (want == DocumentColorsFollowTheme::Off && !str::EqI(mode, StrL("off"))) {
        // the parser takes anything unknown as off
        MaybeDelayedWarningNotification(
            fmt("CmdSetDocumentColorsFollowTheme: unknown mode '%s', use off, smart, legacy or toggle", mode));
        return true;
    }
    SetDocumentColorsFollowTheme(want);
    UpdateDocumentColors();
    ScheduleSaveSettings();
    return true;
}

// --- MouseMode ---

static const Str kMouseModeNames[] = {StrL("default"), StrL("select"), StrL("hand"), StrL("zoom")};
constexpr int kMouseModeCount = dimofi(kMouseModeNames);

// the mode in effect: MouseMode from the settings, or zoom until the app
// closes (CmdSetMouseMode doesn't save zoom)
static MouseMode gMouseMode = MouseMode::Default;
// [CmdSetMouseMode <mode>] for each mode, in MouseMode order
static int gMouseModeCmdIds[kMouseModeCount];

static MouseMode MouseModeFromStr(Str s, bool* ok = nullptr) {
    for (int i = 0; i < kMouseModeCount; i++) {
        if (str::EqI(s, kMouseModeNames[i])) {
            if (ok) {
                *ok = true;
            }
            return (MouseMode)i;
        }
    }
    if (ok) {
        *ok = false;
    }
    return MouseMode::Default;
}

static Str MouseModeToStr(MouseMode mode) {
    return kMouseModeNames[(int)mode];
}

static Str MouseModeDisplayName(MouseMode mode) {
    switch (mode) {
        case MouseMode::Select:
            return Tr("Select Text");
        case MouseMode::Hand:
            return Tr("Hand");
        case MouseMode::Zoom:
            return Tr("Marquee Zoom");
        default:
            return Tr("Default");
    }
}

MouseMode GetMouseMode() {
    return gMouseMode;
}

static bool CanPanPage(DisplayModel* dm) {
    return dm->CanScrollLeft() || dm->CanScrollRight() || dm->CanScrollUp() || dm->CanScrollDown();
}

bool ShowDragHand(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    return win->annotationBeingDragged || (dm && CanPanPage(dm));
}

// Called after links, annotations and other tools have had first pick.
PageCursor GetPageCursor(DisplayModel* dm, Point pt, int pageNo) {
    MouseMode mode = GetMouseMode();
    if (mode == MouseMode::Zoom) {
        return PageCursor::Zoom;
    }
    if (!dm->ValidPageNo(pageNo)) {
        return PageCursor::Arrow;
    }
    if (mode == MouseMode::Select || (mode == MouseMode::Default && dm->IsOverText(pt))) {
        return PageCursor::Text;
    }
    return CanPanPage(dm) ? PageCursor::OpenHand : PageCursor::Arrow;
}

void SetMouseMode(MouseMode mode) {
    gMouseMode = mode;
    if (mode == MouseMode::Zoom) {
        return;
    }
    Str s = MouseModeToStr(mode);
    if (!str::Eq(gSettings->mouseMode, s)) {
        str::ReplaceWithCopy(&gSettings->mouseMode, s);
        ScheduleSaveSettings();
    }
}

static TempStr MouseModeCommandNameTemp(MouseMode mode) {
    return fmt(Tr("Mouse Mode: %s").s, MouseModeDisplayName(mode));
}

// the UI language changed
static void TranslateMouseModeCommandNames() {
    for (int i = 0; i < kMouseModeCount; i++) {
        if (CustomCommand* cmd = FindCustomCommand(gMouseModeCmdIds[i])) {
            SetCustomCommandName(cmd, MouseModeCommandNameTemp((MouseMode)i));
        }
    }
}

// the settings were (re)loaded: they decide the mode again
void CreateMouseModeCommands() {
    gMouseMode = MouseModeFromStr(gSettings->mouseMode);
    for (int i = 0; i < kMouseModeCount; i++) {
        MouseMode mode = (MouseMode)i;
        auto* args = NewStringArg(kCmdArgMode, MouseModeToStr(mode));
        // with the mode: a plain CmdSetMouseMode in Shortcuts goes to the next
        // mode and must not find one of these by its definition
        TempStr definition = str::JoinTemp(StrL("CmdSetMouseMode "), MouseModeToStr(mode));
        TempStr name = MouseModeCommandNameTemp(mode);
        gMouseModeCmdIds[i] = CreateCustomCommand(definition, CmdSetMouseMode, args, name)->id;
    }
}

int MouseModeCmdId(MouseMode mode) {
    return gMouseModeCmdIds[(int)mode];
}

// [CmdSetMouseMode hand] sets the mode, without an argument it goes to the next one
void RunSetMouseModeCmd(MainWindow* win, CustomCommand* cmd) {
    Str s = GetCommandStringArg(cmd, kCmdArgMode, {});
    MouseMode mode = (MouseMode)(((int)gMouseMode + 1) % kMouseModeCount);
    if (len(s) > 0) {
        bool ok = false;
        mode = MouseModeFromStr(s, &ok);
        if (!ok) {
            MaybeDelayedWarningNotification(
                fmt("CmdSetMouseMode: unknown mode '%s', use default, select, hand or zoom", s));
            return;
        }
    }
    SetMouseMode(mode);
    if (win) {
        ShowTemporaryNotification(win, fmt(Tr("Mouse mode: %s").s, MouseModeDisplayName(mode)));
    }
}

// --- toolbar mode ---

// [CmdSetToolbarMode <mode>] for each kToolbar* mode
static int gToolbarModeCmdIds[dimofi(kToolbarModesInMenu)];

Str ToolbarModeDisplayName(int mode) {
    switch (mode) {
        case kToolbarOverlay:
            return Tr("Overlay");
        case kToolbarHide:
            return Tr("Hide");
        default:
            return Tr("Show");
    }
}

static TempStr ToolbarModeCommandNameTemp(int mode) {
    return fmt(Tr("Toolbar: %s").s, ToolbarModeDisplayName(mode));
}

// the UI language changed
static void TranslateToolbarModeCommandNames() {
    for (int mode : kToolbarModesInMenu) {
        if (CustomCommand* cmd = FindCustomCommand(gToolbarModeCmdIds[mode])) {
            SetCustomCommandName(cmd, ToolbarModeCommandNameTemp(mode));
        }
    }
}

// in the order of the menu: it checks a range of these ids
void CreateToolbarModeCommands() {
    for (int mode : kToolbarModesInMenu) {
        Str modeStr = SeqStrByIndex(gToolbarModeNames, mode);
        auto* args = NewStringArg(kCmdArgMode, modeStr);
        TempStr definition = str::JoinTemp(StrL("CmdSetToolbarMode "), modeStr);
        TempStr name = ToolbarModeCommandNameTemp(mode);
        gToolbarModeCmdIds[mode] = CreateCustomCommand(definition, CmdSetToolbarMode, args, name)->id;
    }
}

int ToolbarModeCmdId(int mode) {
    return gToolbarModeCmdIds[mode];
}

// [CmdSetToolbarMode overlay] sets the mode (in fullscreen that of fullscreen),
// without an argument it goes to the next one
void RunSetToolbarModeCmd(MainWindow* win, CustomCommand* cmd) {
    Str s = GetCommandStringArg(cmd, kCmdArgMode, {});
    if (len(s) == 0) {
        OnMenuViewShowHideToolbar(win);
        return;
    }
    int mode = SeqStrIndexIS(gToolbarModeNames, s);
    if (mode < 0) {
        MaybeDelayedWarningNotification(fmt("CmdSetToolbarMode: unknown mode '%s', use show, overlay or hide", s));
        return;
    }
    SetToolbarModeForWindow(win, mode);
}

// A toggle command given the state it is already in, e.g. [CmdToggleToolbar off]
// with the toolbar hidden, does nothing (#5067).
bool ToggleCmdIsNoOp(MainWindow* win, CustomCommand* cmd, int cmdId) {
    if (!GetCommandArg(cmd, kCmdArgState)) {
        return false;
    }
    bool on = false;
    if (!ToggleCmdState(win, cmd, cmdId, on)) {
        return false;
    }
    return GetCommandBoolArg(cmd, kCmdArgState, !on) == on;
}

// The image file the current tab is showing, or empty when it isn't showing
// one. The image editor takes a path rather than reaching into the tab itself.
Str CurrentImageTabPathTemp(MainWindow* win) {
    if (!win) {
        return {};
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || len(tab->filePath) == 0) {
        return {};
    }
    if (tab->GetEngineType() != kindEngineImage) {
        return {};
    }
    return tab->filePath;
}

// Run the print dialog from the message loop rather than from whatever loop
// delivered the WM_COMMAND. TranslateAcceleratorW sends it from inside a win32k
// user-mode callback, and menu commands come from the menu's modal loop, so
// calling PrintCurrentFile() directly nests the modal dialog inside one of
// those. That matters more than it used to: on Windows 11 PrintDlgExW shows the
// out-of-process unified print dialog and blocks on it with
// CoWaitForMultipleHandles, and it has been seen to never return - the dialog
// vanishes and the app hangs with PrintDlgExW still on the stack.
void PrintCurrentFileDeferred(MainWindow* win) {
    // the window can be closed between posting this and running it
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    PrintCurrentFile(win);
}

void PrintSelectionDeferred(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    PrintCurrentFile(win, false, true);
}

// A gesture that writes to the document as it goes (a resize drag writes the
// annotation on every mouse move) should still be a single undo step, so it
// holds one journal operation open from start to end. Both calls are safe to
// make when there is nothing open, which keeps the many ways a gesture can end
// (mouse up, Esc, the annotation deleted, the document closed) from leaking it.
void BeginPdfEditOperation(MainWindow* win, const char* name) {
    if (!win || win->pdfEditOperationActive) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    EngineMupdfBeginOperation(engine, name);
    win->pdfEditOperationActive = true;
}

void EndPdfEditOperation(MainWindow* win) {
    if (!win || !win->pdfEditOperationActive) {
        return;
    }
    win->pdfEditOperationActive = false;
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine) {
        EngineMupdfEndOperation(engine);
    }
}

void ReplaceColor(ParsedColor& col, Str maybeColor) {
    ParsedColor c;
    ParseColor(c, maybeColor);
    if (c.parsedOk) {
        SetColorText(col, SerializeColorTemp(c.col));
    }
}

EBookUI* GetEBookUI() {
    if (!gSettings) return nullptr;
    return &gSettings->eBookUI;
}

// ok for tab to be null
void SelectTabInWindow(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    auto* win = tab->win;
    if (IsCurrentTab(win, tab)) {
        return;
    }
    TabsSelect(win, win->GetTabIdx(tab));
}

bool ReadDisplayChecked(MainWindow* win, int cmdId) {
    auto* tab = win ? win->CurrentTab() : nullptr;
    auto* md = tab ? tab->AsMarkdown() : nullptr;
    if (!md || !md->readSource) return false;
    if (cmdId == CmdReadModeSentenceLines) return md->sentenceLines;
    if (cmdId == CmdReadModeBilingual) return md->language == MarkdownModel::Language::Bilingual;
    if (cmdId == CmdReadModeTranslated) return md->language == MarkdownModel::Language::Translated;
    return md->language == MarkdownModel::Language::Original;
}

// Recheck before each paragraph. Never fall back to another provider or send
// more text to a changed endpoint without another user command.
static TempStr ReaderTranslationKey(TranslateEngine engine) {
    if (!EngineIsAI(engine) || !IsAIChatAllowed() || !HasPermission(Perm::CopySelection) ||
        !IsEngineAvailable(engine)) {
        return {};
    }
    auto& ai = gSettings->customAI;
    return fmt("%s\n%s\n%s\n%s\n%s", EngineDisplayName(engine), DefaultSourceLanguageTemp(),
               DefaultDestinationLanguageTemp(), ai.baseURL, ai.model);
}

void SetReadDisplay(MainWindow* win, int cmdId) {
    auto* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !tab->IsReadMode()) return;
    auto* md = tab->AsMarkdown();
    if (cmdId == CmdReadModeSentenceLines) {
        {
            ScopedMutex scope(&md->docAccess);
            md->sentenceLines = !md->sentenceLines;
        }
        md->ReloadReadPage();
        return;
    }
    auto mode = MarkdownModel::Language::Original;
    if (cmdId == CmdReadModeTranslated) mode = MarkdownModel::Language::Translated;
    if (cmdId == CmdReadModeBilingual) mode = MarkdownModel::Language::Bilingual;
    Str key;
    if (mode != MarkdownModel::Language::Original) {
        key = ReaderTranslationKey(EngineFromName(gSettings->translateEngine));
        if (len(key) == 0) {
            ShowWarningNotification(
                win, Tr("Choose an available AI translator and target language in Translate Selection first."),
                kNotif5SecsTimeOut);
            return;
        }
    }
    {
        ScopedMutex scope(&md->docAccess);
        md->readerTabId = tab->lifetimeId;
        md->translationPaused = false;
        if (mode == MarkdownModel::Language::Original) {
            md->translationRequest = 0;
        } else if (!str::Eq(key, md->translationKey)) {
            md->translationRequest = 0;
            str::ReplaceWithCopy(&md->translationKey, key);
            for (auto* p : md->readPages) {
                for (int i = 0; i < len(p->translated); i++) p->translated.SetAt(i, StrL(""));
            }
        }
        md->language = mode;
    }
    md->ReloadReadPage();
}

// The worker owns just the prepared request, never a pointer into the model.
// A tab lifetime plus a per-request number rejects stale completions after
// closing, refreshing, switching languages or returning to the original.
struct ReaderTranslation {
    u64 tabId = 0;
    u64 request = 0;
    int page = 0;
    int block = 0;
    TranslationJob job;
    bool ok = false;
    Str result;
    ~ReaderTranslation() { str::Free(result); }
};

static WindowTab* FindReaderTab(u64 id) {
    for (auto* win : gWindows) {
        for (auto* tab : win->Tabs()) {
            if (tab->lifetimeId == id && tab->IsReadMode()) return tab;
        }
    }
    return nullptr;
}

static void TranslateNextBlock(WindowTab* tab, bool changed);

static void ReadTranslationFailed(WindowTab* tab, Str error) {
    auto* win = tab->win;
    if (IsCurrentTab(win, tab)) {
        ShowWarningNotification(win, error, kNotif5SecsTimeOut);
        SetReadDisplay(win, CmdReadModeOriginal);
    } else {
        auto* md = tab->AsMarkdown();
        ScopedMutex scope(&md->docAccess);
        md->language = MarkdownModel::Language::Original;
        md->translationPaused = true;
    }
}

static void ReadTranslationDone(ReaderTranslation* task) {
    AutoDelete cleanup(task);
    auto* tab = FindReaderTab(task->tabId);
    if (!tab) return;
    auto* md = tab->AsMarkdown();
    if (md->translationRequest != task->request) return;
    md->translationRequest = 0;
    if (!task->ok) {
        ReadTranslationFailed(tab, FormatTranslationErrorForDisplayTemp(task->job.backend, task->result));
        return;
    }
    {
        ScopedMutex scope(&md->docAccess);
        auto* p = md->LoadedReadPage(task->page);
        if (!p) return;
        p->translated.SetAt(task->block, task->result);
    }
    // Navigation while the provider was working changes which page is next.
    TranslateNextBlock(tab, true);
}

static void TranslateReadBlock(ReaderTranslation* task) {
    task->ok = RunTranslationJob(task->job, task->result);
    if (!uitask::Post(MkFunc0(ReadTranslationDone, task), "ReadTranslationDone")) delete task;
}

static void TranslateNextBlock(WindowTab* tab, bool changed) {
    auto* md = tab->AsMarkdown();
    if (!IsCurrentTab(tab->win, tab)) {
        md->translationPaused = true;
        return;
    }
    if (md->translationPaused) {
        md->translationPaused = false;
        md->ReloadReadPage();
        return;
    }
    if (md->language == MarkdownModel::Language::Original || md->translationRequest) return;
    auto engine = EngineFromName(gSettings->translateEngine);
    if (!str::Eq(md->translationKey, ReaderTranslationKey(engine)) ||
        (!gDisableDocumentRestrictions && !md->readSource->allowsCopyingText)) {
        ReadTranslationFailed(tab, Tr("Translation settings changed. Choose a reading language again."));
        return;
    }
    int page = md->CurrentPageNo();
    int index = -1;
    Str text;
    {
        ScopedMutex scope(&md->docAccess);
        auto* p = md->LoadedReadPage(page);
        if (!p) return;
        for (auto& b : p->blocks) {
            if (len(p->plain[b.index]) && !len(p->translated[b.index])) {
                index = b.index;
                text = str::DupTemp(p->plain[index]);
                break;
            }
        }
    }
    if (index < 0) {
        if (changed) md->ReloadReadPage();
        return;
    }
    auto* task = new ReaderTranslation();
    task->job.quiet = true;
    task->tabId = tab->lifetimeId;
    task->page = page;
    task->block = index;
    Str error;
    if (!PrepareTranslation(BackendFromEngine(engine), DefaultSourceLanguageTemp(), DefaultDestinationLanguageTemp(),
                            text, task->job, error)) {
        delete task;
        ReadTranslationFailed(tab, error);
        str::Free(error);
        return;
    }
    static u64 nextRequest = 0;
    task->request = md->translationRequest = ++nextRequest;
    RunAsync(MkFunc0(TranslateReadBlock, task), StrL("TranslateReadBlock"));
}

static void StartReadTranslation(u64* id) {
    AutoDelete cleanup(id);
    if (auto* tab = FindReaderTab(*id)) TranslateNextBlock(tab, false);
}

void QueueReadTranslation(u64 tabId) {
    auto* id = new u64(tabId);
    if (!uitask::Post(MkFunc0(StartReadTranslation, id), "ReadTranslation")) delete id;
}

struct ReadModeJump {
    u64 sourceId;
    EngineBase* engine;
    int page;
    RectF box;
};

static void RunReadModeJump(ReadModeJump* jump) {
    AutoDelete cleanup(jump);
    for (auto* win : gWindows) {
        for (auto* tab : win->Tabs()) {
            if (tab->lifetimeId != jump->sourceId || tab->GetEngine() != jump->engine) continue;
            SelectTabInWindow(tab);
            if (IsMainWindowValidAndNotClosing(win) && win->CurrentTab() == tab && tab->GetEngine() == jump->engine &&
                tab->ctrl->ValidPageNo(jump->page)) {
                tab->ctrl->ScrollTo(jump->page, jump->box, 0);
            }
            return;
        }
    }
}

// Switching tabs can detach a browser. Leave its navigation callback first.
void PostReadModeJump(u64 sourceId, EngineBase* engine, int pageNo, RectF box) {
    auto* data = new ReadModeJump{sourceId, engine, pageNo, box};
    if (!uitask::Post(MkFunc0(RunReadModeJump, data), "ReadModeJump")) delete data;
}

// The PDF stays open with its selection, zoom and any unsaved edits. A reader
// identifies its source by tab lifetime as well as engine (a reload replaces it).
void ToggleReadMode(MainWindow* win) {
    auto* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !tab->CanToggleReadMode()) {
        return;
    }
    int page = tab->ctrl->CurrentPageNo();
    if (tab->IsReadMode()) {
        auto* md = tab->AsMarkdown();
        for (auto* source : win->Tabs()) {
            if (source->lifetimeId == md->readSourceTabId && source->GetEngine() == md->readSource) {
                SelectTabInWindow(source);
                if (IsMainWindowValidAndNotClosing(win) && win->CurrentTab() == source && source->ctrl &&
                    source->ctrl->ValidPageNo(page) && source->ctrl->CurrentPageNo() != page) {
                    source->ctrl->GoToPage(page, true);
                }
                break;
            }
        }
        if (IsWindowTabValid(tab)) {
            CloseTab(tab, false);
        }
        return;
    }

    auto* engine = tab->GetEngine();
    if (!engine || !tab->ctrl->ValidPageNo(page)) {
        return;
    }
    for (auto* other : win->Tabs()) {
        auto* md = other->AsMarkdown();
        if (md && md->readSourceTabId == tab->lifetimeId && md->readSource == engine) {
            SelectTabInWindow(other);
            if (IsMainWindowValidAndNotClosing(win) && win->ctrl == md) {
                md->RefreshReadMode(page);
            }
            return;
        }
    }

    auto* reader = MarkdownModel::CreateReadMode(engine, tab->lifetimeId, page, win->cbHandler);
#ifndef SUMATRA_NG
    // Creating WebView2 can pump messages. Check that the source is still current.
    bool ready = reader->SetParentWindow(win, win->hwndCanvas);
    if (!IsMainWindowValidAndNotClosing(win) || win->CurrentTab() != tab || tab->GetEngine() != engine) {
        delete reader;
        return;
    }
    if (!ready) {
        delete reader;
        ShowWarningNotification(win, Tr("Read Mode requires WebView2."), kNotif5SecsTimeOut);
        return;
    }
    reader->RemoveParentWindow();
#endif
    Str title = fmt("%s - %s", Tr("Read Mode"), tab->GetTabTitle());
    SaveCurrentWindowTab(win);
    auto* view = new WindowTab(win);
    view->SetFilePath({});
    view->SetDisplayName(title);
    view->skipHistory = true;
    view->ctrl = reader;
    AddTabToWindow(win, view);
    LoadModelIntoTab(view);
}

// True while a tab is mid-load (async open). Used so we don't treat a plain
// home/empty window as "still loading" for WindowState bookkeeping.
bool WindowHasDocumentLoading(MainWindow* win) {
    if (!win) {
        return false;
    }
    for (WindowTab* tab : win->Tabs()) {
        if (tab->loadState == WindowTab::LoadState::Loading || tab->loadState == WindowTab::LoadState::LoadedPending) {
            return true;
        }
    }
    return false;
}

// ebook and comic formats, where a same-named image is a cover; next to a PDF
// it's often unrelated (a plot exported as "a.pdf" and "a.png", #6414)
static bool HasSiblingCover(FileType ft) {
    return ft == FileType::Epub || ft == FileType::Mobi || ft == FileType::Fb2 || ft == FileType::Fb2z ||
           ft == FileType::PalmDoc || ft == FileType::Lit || IsEngineCbxSupportedFileType(ft);
}

// an image next to an ebook with the same base name (Calibre puts a
// "Title.jpg" cover next to "Title.epub") beats page 1 as the thumbnail
static TempStr FindCoverImageTemp(Str docPath) {
    static const char* kCoverExts[] = {".jpg", ".jpeg", ".png"};
    if (!HasSiblingCover(GuessFileTypeFromName(docPath, true))) {
        return {};
    }
    TempStr noExt = path::GetPathNoExtTemp(docPath);
    for (const char* ext : kCoverExts) {
        TempStr cover = str::JoinTemp(noExt, Str(ext));
        if (str::EqI(cover, docPath)) {
            continue;
        }
        if (file::Exists(cover)) {
            return cover;
        }
    }
    return {};
}

void TogglePageInfoHelper(MainWindow* win) {
    if (!win) {
        return;
    }
    if (GetPageInfoBarMode() != PageInfoBarMode::Notification) {
        win->pageInfoWanted = !win->pageInfoWanted;
        PageInfoBarChanged(win);
        return;
    }
    if (win->pageInfoWanted) {
        win->pageInfoWanted = false;
        RemoveNotificationsForGroup(win, kNotifPageInfo);
        return;
    }
    win->pageInfoWanted = true;
    ShowPageInfoIfWanted(win);
}

void RenameFileInHistory(Str oldPath, Str newPath) {
    logf("RenameFileInHistory: oldPath: '%s', newPath: '%s'\n", oldPath, newPath);
    if (path::IsSame(oldPath, newPath)) {
        return;
    }
    FileState* fs = FileHistoryFindByPath(newPath);
    bool oldIsPinned = false;
    int oldOpenCount = 0;
    if (fs) {
        oldIsPinned = fs->isPinned;
        oldOpenCount = fs->openCount;
        FileHistoryRemove(fs);
        // TODO: merge favorites as well?
        if (len(*fs->favorites) > 0) {
            UpdateFavoritesTreeForAllWindows();
        }
        DeleteFileState(fs);
    }
    fs = FileHistoryFindByPath(oldPath);
    if (fs) {
        SetFileStatePath(fs, newPath);
        // merge Frequently Read data, so that a file
        // doesn't accidentally vanish from there
        fs->isPinned = fs->isPinned || oldIsPinned;
        fs->openCount += oldOpenCount;
        // the thumbnail is recreated by LoadDocument
        FreePixmap(fs->thumbnail);
        fs->thumbnail = nullptr;
    }
}

// Locate File: a moved file's history entry (its page, zoom, favorites, ...)
// now belongs to where the file is
void LocateFileInHistory(Str oldPath, Str newPath) {
    RenameFileInHistory(oldPath, newPath);
    FileState* fs = FileHistoryFindByPath(newPath);
    if (fs) {
        fs->isMissing = false;
    }
    ScheduleSaveSettings();
}

// the Locate File dialog's filter: files like the missing one, then all
// ("*.pdf\1*.pdf\1All files\1*.*\1"; "\1" separates, as ng's filters)
TempStr LocateFileFilterTemp(Str oldPath) {
    TempStr ext = path::GetExtTemp(oldPath);
    if (len(ext) == 0) {
        return str::DupTemp(StrL("All files\1*.*\1"));
    }
    return fmt("*%s\1*%s\1All files\1*.*\1", ext, ext);
}

MeasurementUnit cursorPosUnit = MeasurementUnit::pt;

// end-of-document hint for "open next file in folder" discoverability
Kind kNotifNextFileHint = "nextFileHint";

void DismissNextFileScrollHint(MainWindow* win) {
    if (!win) {
        return;
    }
    RemoveNotificationsForGroup(win, kNotifNextFileHint);
}

void ToggleContinuousView(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return;
    }
    DisplayMode newMode = win->ctrl->GetDisplayMode();
    switch (newMode) {
        case DisplayMode::SinglePage:
        case DisplayMode::Continuous:
            newMode = IsContinuous(newMode) ? DisplayMode::SinglePage : DisplayMode::Continuous;
            break;
        case DisplayMode::Facing:
        case DisplayMode::ContinuousFacing:
            newMode = IsContinuous(newMode) ? DisplayMode::Facing : DisplayMode::ContinuousFacing;
            break;
        case DisplayMode::BookView:
        case DisplayMode::ContinuousBookView:
            newMode = IsContinuous(newMode) ? DisplayMode::BookView : DisplayMode::ContinuousBookView;
            break;
        default:
            break;
    }
    SwitchToDisplayMode(win, newMode);
}

void ShowZoomNotification(MainWindow* win, float zoomLevel) {
    // don't show zoom info if showing page info
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (wnd) {
        return;
    }
    NotificationCreateArgs args;
    args.groupId = kNotifZoomOrView;
    args.timeoutMs = 2000;
    args.win = win;
    args.msg = BuildZoomString(zoomLevel);
    ShowNotification(args);
}

void ShowTrimScanProgress(MainWindow* win, int done, int total) {
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifTrimScan);
    if (total <= 0 || done >= total) {
        if (wnd) {
            RemoveNotificationsForGroup(win, kNotifTrimScan);
        }
        return;
    }
    int perc = CalcPerc(done, total);
    TempStr msg = RtlPercentagesTemp(fmt(Tr("Finding page margins (%d%%)").s, perc));
    if (!wnd) {
        NotificationCreateArgs args;
        args.groupId = kNotifTrimScan;
        args.timeoutMs = kNotifNoTimeout;
        args.win = win;
        // only shown with the tab that is being scanned, gone when it closes
        args.tab = win->CurrentTab();
        args.msg = msg;
        args.plainText = true;
        wnd = ShowNotification(args);
    }
    if (wnd) {
        UpdateNotificationProgress(wnd, msg, perc);
    }
}

void ShowViewModeNotification(MainWindow* win, int cmdId) {
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (wnd) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (cmdId == CmdToggleAutomaticColumns || cmdId == CmdSetColumns) {
        if (!dm) {
            return;
        }
        cmdId = PageLayoutCommand(dm->GetDisplayMode(), dm);
    }
    Str viewName;
    if (cmdId == CmdSinglePageView) {
        viewName = Tr("Single Page");
    } else if (cmdId == CmdFacingView) {
        viewName = Tr("Facing");
    } else if (cmdId == CmdToggleAutomaticColumns) {
        viewName = Tr("Automatic Columns");
    } else if (cmdId == CmdSetColumns) {
        viewName = fmt(Tr("%d Columns").s, dm->GetLayoutColumns());
    } else if (cmdId == CmdBookView) {
        viewName = Tr("Book View");
    } else {
        return;
    }
    TempStr msg = fmt("%s: %s", Tr("View"), viewName);
    NotificationCreateArgs args;
    args.groupId = kNotifZoomOrView;
    args.timeoutMs = 2000;
    args.win = win;
    args.msg = msg;
    ShowNotification(args);
}

// Zoom so that <pageRect> on <pageNo> (<screenRect> on the screen now) fills
// the window, and centre it. A navigation point is added first so Back returns
// to the view you zoomed from (issue #1699).
static void ZoomToPageRect(MainWindow* win, DisplayModel* dm, int pageNo, RectF pageRect, Rect screenRect) {
    Rect viewPort = dm->GetViewPort();
    if (screenRect.dx <= 0 || screenRect.dy <= 0 || viewPort.dx <= 0 || viewPort.dy <= 0) {
        return;
    }

    float fx = (float)viewPort.dx / (float)screenRect.dx;
    float fy = (float)viewPort.dy / (float)screenRect.dy;
    float newZoom = dm->GetZoomVirtual(true) * std::min(fx, fy);
    newZoom = limitValue(newZoom, kZoomMin, kZoomMax);

    // remember the zoom too, so Back undoes the whole zoom
    dm->AddNavPoint(true);
    SmartZoom(win, newZoom, nullptr, false);

    // put the middle of the rectangle in the middle of the window
    Rect rc = dm->CvtToScreen(pageNo, pageRect);
    viewPort = dm->GetViewPort();
    // the rectangle can already be centered on either axis, in which case
    // there's nothing to scroll (ScrollYBy asserts on a 0 delta)
    int dx = rc.x + (rc.dx / 2) - (viewPort.dx / 2);
    int dy = rc.y + (rc.dy / 2) - (viewPort.dy / 2);
    if (0 != dx) {
        dm->ScrollXBy(dx);
    }
    if (0 != dy) {
        dm->ScrollYBy(dy, false);
    }
}

// MouseMode zoom: zoom to a rectangle dragged on the canvas
void ZoomToScreenRect(MainWindow* win, Rect screenRect) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || screenRect.IsEmpty()) {
        return;
    }
    Point center(screenRect.x + screenRect.dx / 2, screenRect.y + screenRect.dy / 2);
    int pageNo = dm->GetPageNoByPoint(center);
    if (!dm->ValidPageNo(pageNo)) {
        pageNo = dm->GetPageNextToPoint(center);
    }
    if (!dm->ValidPageNo(pageNo)) {
        return;
    }
    ZoomToPageRect(win, dm, pageNo, dm->CvtFromScreen(screenRect, pageNo), screenRect);
}

// MouseMode zoom: a click zooms one step in (or out), keeping the clicked
// point under the mouse
void ZoomStepAtPoint(MainWindow* win, Point pt, bool zoomOut) {
    if (!win->ctrl) {
        return;
    }
    float newZoom = win->ctrl->GetNextZoomStep(zoomOut ? kZoomMin : kZoomMax);
    SmartZoom(win, newZoom, &pt, false);
}

// Zoom so that the current selection (Ctrl + drag rectangle or selected text)
// fills the window, and centre it. The selection itself is left alone so it can
// still be copied afterwards.
void ZoomToSelection(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    if (!dm || !tab || !win->showSelection || !tab->selectionOnPage) {
        return;
    }

    // the selection doesn't move in page coordinates while we zoom, so remember
    // it there and map it back to the screen once the new zoom is applied
    int pageNo = 0;
    RectF selPage;
    Rect selScreen;
    bool isFirst = true;
    for (SelectionOnPage& sel : *tab->selectionOnPage) {
        Rect rc = sel.GetRect(dm);
        if (rc.IsEmpty()) {
            continue;
        }
        if (isFirst) {
            pageNo = sel.pageNo;
            selPage = sel.rect;
            selScreen = rc;
            isFirst = false;
            continue;
        }
        selScreen = selScreen.Union(rc);
        if (sel.pageNo == pageNo) {
            selPage = selPage.Union(sel.rect);
        }
    }
    if (isFirst) {
        return;
    }
    ZoomToPageRect(win, dm, pageNo, selPage, selScreen);
}

// Show on every page only the part the selection covers on its first page,
// e.g. to cut the fixed margins off a scanned book (issue #3585).
void TrimPagesToSelection(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    if (!dm || !tab || !win->showSelection || !tab->selectionOnPage || len(*tab->selectionOnPage) == 0) {
        return;
    }

    int pageNo = (*tab->selectionOnPage)[0].pageNo;
    RectF rect;
    for (SelectionOnPage& sel : *tab->selectionOnPage) {
        if (sel.pageNo == pageNo) {
            rect = rect.Union(sel.rect);
        }
    }
    if (rect.IsEmpty()) {
        return;
    }

    DeleteOldSelectionInfo(win, true);
    dm->TrimPagesToRect(pageNo, rect);
    dm->GoToPage(pageNo, false);
}

struct BatchCropInput {
    WindowTab* tab = nullptr;
    EngineBase* engine = nullptr;
    RectF crop;
    int previewPage = 0;
    ~BatchCropInput() { SafeEngineRelease(&engine); }
};

static void ApplyBatchCrop(BatchCropInput* data, Str range) {
    AutoDelete cleanup(data);
    WindowTab* tab = data->tab;
    if (len(range) == 0 || !IsWindowTabValid(tab) || !tab->win || tab != tab->win->CurrentTab() ||
        tab->GetEngine() != data->engine) {
        return;
    }
    Vec<int> pages;
    if (!ParseDeletePages(range, data->engine->PageCount(), pages)) {
        ShowTemporaryNotification(tab->win, Tr("Invalid page range"), kNotif5SecsTimeOut);
        return;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm->SetBatchCrop(pages, data->crop)) {
        ShowTemporaryNotification(tab->win, Tr("The selection does not fit every page in the range"),
                                  kNotif5SecsTimeOut);
        return;
    }
    DeleteOldSelectionInfo(tab->win, true);
    dm->GoToPage(VecContains(pages, data->previewPage) ? data->previewPage : pages[0], false);
}

void CropPagesToSelection(MainWindow* win, CropSelectionScope scope) {
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    if (!dm || !tab || !EngineMupdfIsPdf(dm->GetEngine()) || !IsDrawnRectSelection(win) || !tab->selectionOnPage ||
        len(*tab->selectionOnPage) == 0) {
        return;
    }
    const auto& selection = (*tab->selectionOnPage)[0];
    int page = selection.pageNo;
    RectF box = dm->GetEngine()->PageMediabox(page);
    RectF rect = selection.rect.Intersect(box);
    if (rect.IsEmpty() || box.IsEmpty()) {
        return;
    }
    RectF crop(rect.x - box.x, rect.y - box.y, rect.dx, rect.dy);
    if (scope == CropSelectionScope::CurrentPage) {
        DeleteOldSelectionInfo(win, true);
        dm->SetPageCrop(page, {crop.x / box.dx, crop.y / box.dy, crop.dx / box.dx, crop.dy / box.dy});
        dm->GoToPage(page, false);
        return;
    }
    auto* data = new BatchCropInput{tab, dm->GetEngine(), crop, page};
    data->engine->AddRef();
    ShowDocumentTextDialog(win, Tr("Crop pages to selection"), Tr("Pages"), fmt("1-%d", dm->PageCount()),
                           MkFunc1(ApplyBatchCrop, data));
}

// Read Columns reads one page at a time or pages shown continuously; two pages
// side by side switch to continuous
void ToggleReadColumns(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    bool enable = !dm->GetReadColumns();
    dm->SetReadColumns(enable);
    if (!enable) {
        return;
    }
    DisplayMode mode = dm->GetDisplayMode();
    if (mode != DisplayMode::Continuous && mode != DisplayMode::SinglePage) {
        SwitchToDisplayMode(win, DisplayMode::Continuous, false);
    }
    dm = win->AsFixed();
    if (dm) {
        dm->FitColumnToWindow();
    }
}

// a PDF shown trimmed, by Trim Pages to Selection or Trim Empty Margins
bool CanSaveTrimmedPages(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm || !EngineMupdfIsPdf(dm->GetEngine())) {
        return false;
    }
    return dm->HasSaveableTrim();
}

// "foo.pdf" => "foo trimmed.pdf", next to it
TempStr TrimmedPagesPathTemp(Str srcPath) {
    TempStr seed = IsOpenCachePath(srcPath) ? path::GetBaseNameTemp(srcPath) : str::DupTemp(srcPath);
    return fmt("%s trimmed.pdf", path::GetPathNoExtTemp(seed));
}

// Save the PDF with each page's CropBox set to the part the view shows, so
// every viewer shows it trimmed. Content outside stays in the file (#6520)
bool SaveTrimmedPages(MainWindow* win, Str dstPath) {
    if (!CanSaveTrimmedPages(win)) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm->GetEngine();
    Vec<RectF> boxes;
    for (int pageNo = 1; pageNo <= engine->PageCount(); pageNo++) {
        RectF mb = engine->PageMediabox(pageNo);
        RectF userCrop = dm->GetPageCrop(pageNo);
        RectF box;
        if (dm->HasVerticalTrim()) {
            // the top / bottom trims, with the user crop and given-back edges
            // of the upright page: the view's rotation doesn't change the file
            box = dm->PageVerticalTrimBox(pageNo, 0).Intersect(mb);
        } else if (userCrop.IsEmpty()) {
            if (dm->GetTrimEmptyMargins()) {
                box = engine->PageContentBox(pageNo).Intersect(mb);
            }
        } else {
            box = {mb.x + userCrop.x * mb.dx, mb.y + userCrop.y * mb.dy, userCrop.dx * mb.dx, userCrop.dy * mb.dy};
        }
        VecAppend(boxes, box);
    }

    bool ok = EngineMupdfSaveCropped(engine, dstPath, boxes);
    Str msg = ok ? Str(fmt(Tr("Saved trimmed pages to '%s'").s, dstPath)) : Tr("Failed to save a file");
    ShowTemporaryNotification(win, msg);
    return ok;
}

void ShowWholePages(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetUserCrop({});
    dm->SetScrollState(state);
}

void ToggleCropPreview(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->HasUserCrop()) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetCropPreview(!dm->GetCropPreview());
    dm->SetScrollState(state);
}

static Str gTestDocumentText;

void SetTestDocumentText(Str text) {
    str::ReplaceWithCopy(&gTestDocumentText, text);
}

bool TakeTestDocumentText(Str& text) {
    if (len(gTestDocumentText) == 0) {
        return false;
    }
    text = str::DupTemp(gTestDocumentText);
    str::Free(gTestDocumentText);
    gTestDocumentText = {};
    return true;
}

// what CmdToggleCursorPosition would switch to. The tip cycles pt -> mm -> in
// and then closes, so the command palette can't say true / false; naming the
// next unit here keeps it in step with ToggleCursorPositionInDoc() below
// next state of the cursor-position tip, for the command palette
Str NextCursorPositionUnitName(MainWindow* win) {
    if (!win || !win->AsFixed()) {
        return {};
    }
    if (!GetNotificationForGroup(win, kNotifCursorPos)) {
        return StrL("pt");
    }
    if (cursorPosUnit == MeasurementUnit::pt) {
        return StrL("mm");
    }
    if (cursorPosUnit == MeasurementUnit::mm) {
        return StrL("in");
    }
    return StrL("off");
}

bool IsManualDocHtmlPage(Str path) {
    if (len(path) == 0 || !str::EndsWithI(path, StrL(".html"))) {
        return false;
    }
    if (str::EqI(path, StrL("manual.shell.html"))) {
        return false;
    }
    return true;
}

// The manual's theme switch (docs/theme.js) has a third option that follows the
// app: announce the app's scheme and the HelpTheme setting before the script
// runs, and hand the exact window colors to manual.css so "app" mode matches
// the native window.
Str ManualInjectThemeCss(Str html) {
    TempStr bg = SerializeColorTemp(ThemeWindowBackgroundColor());
    TempStr fg = SerializeColorTemp(ThemeWindowTextColor());
    Str scheme = IsLightColor(ThemeWindowBackgroundColor()) ? StrL("light") : StrL("dark");
    // theme.js calls the follow-the-app option "system"
    Str pref = HelpThemePref();
    if (str::Eq(pref, StrL("app"))) {
        pref = StrL("system");
    }
    TempStr script =
        fmt("<script>window.SumatraAppTheme=\"%s\";window.SumatraManualTheme=\"%s\"</script>", scheme, pref);
    TempStr css =
        fmt("<style id=\"sumatra-manual-theme\">"
            "html[data-theme-pref=\"system\"]{--bg-primary:%s;--bg-elevated:%s;--text-primary:%s;--link-color:%s}"
            "</style>",
            bg, bg, fg, fg);

    int scriptAt = str::IndexOfI(html, StrL("<head>"));
    scriptAt = scriptAt < 0 ? 0 : scriptAt + len(StrL("<head>"));
    int cssAt = str::IndexOfI(html, StrL("</head>"));
    if (cssAt < scriptAt) {
        cssAt = scriptAt;
    }
    str::Builder result;
    result.Reserve(len(html) + len(script) + len(css));
    result.Append(Str(html.s, scriptAt));
    result.Append(script);
    result.Append(Str(html.s + scriptAt, cssAt - scriptAt));
    result.Append(css);
    result.Append(Str(html.s + cssAt, len(html) - cssAt));
    return result.TakeStr();
}

TempStr DocURIToWebUrlTemp(Str docURI) {
    if (len(docURI) == 0) {
        docURI = Str(kManualDefaultDocURI);
    }
    if (len(docURI) > 0 && docURI.s[0] == '/') {
        return fmt("https://www.sumatrapdfreader.org/docs%s", docURI);
    }
    return fmt("https://www.sumatrapdfreader.org/docs/%s", docURI);
}

// Pick the center of the visible part of the current page when a command has
// no usable canvas point, as happens after clicking an annotation-toolbar button.
bool SetPointToVisiblePage(DisplayModel* dm, Point& pt, int& pageNo) {
    pageNo = dm->FirstVisiblePageNo();
    if (!dm->ValidPageNo(pageNo)) {
        pageNo = dm->CurrentPageNo();
    }
    if (!dm->ValidPageNo(pageNo)) {
        return false;
    }
    PageInfo* pi = dm->GetPageInfo(pageNo);
    Size viewport = dm->GetViewPort().Size();
    Rect visible = pi->pageOnScreen.Intersect(Rect{0, 0, viewport.dx, viewport.dy});
    if (visible.IsEmpty()) {
        visible = pi->pageOnScreen;
    }
    if (visible.IsEmpty()) {
        return false;
    }
    pt = Point(visible.x + (visible.dx / 2), visible.y + (visible.dy / 2));
    return true;
}

// Openable files in one directory, for next/prev and the end-of-document hint.
// Built on a background thread: a folder of tens of thousands of files must
// not freeze the UI (discussion #6014).
Str gNextPrevDir = {};

StrVec gNextPrevDirCache;

// Take ownership of src's pages so a 50k-file result isn't copied on the UI thread.
void StealStrVec(StrVec& dst, StrVec& src) {
    dst.Reset();
    dst.first = src.first;
    dst.last = src.last;
    dst.sortIndexes = src.sortIndexes;
    dst.nextPageSize = src.nextPageSize;
    dst.size = src.size;
    dst.dataSize = src.dataSize;
    src.first = nullptr;
    src.last = nullptr;
    src.sortIndexes = nullptr;
    src.size = 0;
    src.nextPageSize = 256;
}

bool gNextPrevDirReady = false;

bool gNextPrevDirScanning = false;

static void RunReloadTab(u64* id) {
    u64 lifetimeId = *id;
    delete id;

    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (tab->lifetimeId == lifetimeId) {
                ReloadTab(win, tab);
                return;
            }
        }
    }
}

static void ScheduleReloadTab(u64 lifetimeId) {
    auto* id = new u64(lifetimeId);
    if (!uitask::Post(MkFunc0(RunReloadTab, id), "ReloadTab")) {
        delete id;
    }
}

// Capture the tab's identity on the UI thread before the watcher can run.
WatchedFile* WatchTabChanges(WindowTab* tab, Str path) {
    return FileWatcherSubscribe(path, {ScheduleReloadTab, tab->lifetimeId}, true);
}

// Called from the AUTO_RELOAD_TIMER tick. Returns true if the file changed
// since the previous tick, i.e. whoever is writing it isn't done: the caller
// then re-arms the timer instead of reloading a half-written document.
//
// The first tick after a notification always reports "changing" (there's no
// previous state to compare against), so a reload happens one interval later
// than it used to. That's deliberate: a LaTeX run used to produce two reloads,
// one of a truncated file ("document has no pages") and one of the finished
// file.
//
// Gives up after kAutoReloadMaxWaitMs so a file that is appended to
// continuously (a log being tailed) still reloads.
//
// Note: file::GetSize()/GetModificationTime() go through the 1-hour network
// attribute cache, so on a network drive both values look stable right away
// and we reload immediately, as before.
static bool AutoReloadFileStillChanging(WindowTab* tab) {
    if (len(tab->filePath) == 0) {
        return false;
    }
    u64 now = GetTickCount64();
    if (tab->autoReloadStartMs == 0) {
        tab->autoReloadStartMs = now;
    } else if (now - tab->autoReloadStartMs > kAutoReloadMaxWaitMs) {
        logf("AutoReloadFileStillChanging: '%s' still changing after %d ms, reloading anyway\n", tab->filePath,
             (int)(now - tab->autoReloadStartMs));
        AutoReloadResetFileState(tab);
        return false;
    }

    i64 size = file::GetSize(tab->filePath);
    FILETIME modTime = file::GetModificationTime(tab->filePath);
    bool changed = (size != tab->autoReloadSize) || !FileTimeEq(modTime, tab->autoReloadModTime);
    tab->autoReloadSize = size;
    tab->autoReloadModTime = modTime;
    if (changed) {
        return true;
    }
    AutoReloadResetFileState(tab);
    return false;
}

AutoReloadAction DecideAutoReload(WindowTab* tab, AutoReloadTrigger trigger) {
    if (!tab || !tab->reloadOnFocus) {
        return AutoReloadAction::Nothing;
    }
    if (tab->autoReloadInFlight) {
        // a background reload is already running; it swaps on finish (or sets
        // reloadOnFocus again), so just check back later
        return trigger == AutoReloadTrigger::TabFocus ? AutoReloadAction::Nothing : AutoReloadAction::Retry;
    }
    if (tab->ignoreNextAutoReload) {
        tab->ignoreNextAutoReload = false;
        if (!FileChangedSinceOwnSave(tab)) {
            tab->reloadOnFocus = false;
            return AutoReloadAction::Nothing;
        }
        logf("DecideAutoReload: '%s' changed after our save\n", tab->filePath);
    }
    if (trigger == AutoReloadTrigger::TabFocus) {
        tab->reloadOnFocus = false;
        return AutoReloadAction::Reload;
    }
    // A popup can hold a page element. An active writer can leave a partial document.
    if (trigger == AutoReloadTrigger::TimerInMenu || AutoReloadFileStillChanging(tab)) {
        return AutoReloadAction::Retry;
    }
    return AutoReloadAction::Reload;
}

void EnsureNextPrevDirScan(Str filePath) {
    if (len(filePath) == 0 || !CanAccessDisk() || gPluginMode) {
        return;
    }
    TempStr dir = path::GetDirTemp(filePath);
    if (path::IsSame(dir, gNextPrevDir) && (gNextPrevDirReady || gNextPrevDirScanning)) {
        return;
    }
    StartNextPrevDirScan(dir);
}

// nullptr if the background listing is still running. Do not copy the vector.
StrVec* GetNextPrevFilesReady(Str path) {
    EnsureNextPrevDirScan(path);
    if (!gNextPrevDirReady) {
        return nullptr;
    }
    RemoveFailedFiles(gNextPrevDirCache);
    // `path` itself is often one of the removed ones: it's the file we're
    // navigating away from and it may have just failed to load (the error page)
    // or be an unsupported type opened explicitly. Callers locate it in the list
    // to know where to continue from, so it has to be there (#5917)
    InsertSortedNatural(&gNextPrevDirCache, path);
    return &gNextPrevDirCache;
}

#if OS_WIN

// {AA509086-5CA9-4C25-8F95-589D3C07B48A}
static const GUID kClsidVirtualDesktopManager = {0xAA509086,
                                                 0x5CA9,
                                                 0x4C25,
                                                 {0x8F, 0x95, 0x58, 0x9D, 0x3C, 0x07, 0xB4, 0x8A}};

// {A5CD92FF-29BE-454C-8D04-D82879FB3F1B}
static const GUID kIidVirtualDesktopManager = {0xA5CD92FF,
                                               0x29BE,
                                               0x454C,
                                               {0x8D, 0x04, 0xD8, 0x28, 0x79, 0xFB, 0x3F, 0x1B}};

// returns nullptr on Windows without virtual desktops (e.g. Win7) or on failure.
// COM is already initialized (AutoOleUninitialize in WinMain) by the time we call this.
ISumatraVirtualDesktopManager* CreateVirtualDesktopManager() {
    ISumatraVirtualDesktopManager* mgr = nullptr;
    CoCreateInstance(kClsidVirtualDesktopManager, nullptr, CLSCTX_ALL, kIidVirtualDesktopManager, (void**)&mgr);
    return mgr;
}

// true if hwnd is on the user's current virtual desktop. Defaults to true when
// we can't tell (no manager on Win7, or the query fails), preserving the old
// "reuse the first instance window" behavior.
bool IsWindowOnCurrentDesktop(ISumatraVirtualDesktopManager* vdm, HWND hwnd) {
    if (!vdm || !hwnd) {
        return true;
    }
    BOOL onCurrent = FALSE;
    HRESULT hr = vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &onCurrent);
    if (FAILED(hr)) {
        return true;
    }
    return onCurrent != FALSE;
}

OtherDesktopOpen GetOtherDesktopOpen() {
    Str v = gSettings->openOnOtherDesktop;
    if (str::Eq(v, StrL("move"))) {
        return OtherDesktopOpen::Move;
    }
    if (str::Eq(v, StrL("copy"))) {
        return OtherDesktopOpen::Copy;
    }
    return OtherDesktopOpen::Switch;
}

// True if hwnd is on the current virtual desktop, regardless of OpenOnOtherDesktop.
bool IsOnCurrentDesktop(HWND hwnd) {
    ISumatraVirtualDesktopManager* vdm = CreateVirtualDesktopManager();
    bool res = IsWindowOnCurrentDesktop(vdm, hwnd);
    if (vdm) {
        vdm->Release();
    }
    return res;
}

// Focusing a window on another virtual desktop makes Windows switch the user
// to that desktop, so a window there is not a usable activation target (#5630).
// OpenOnOtherDesktop = switch opts back in to switching.
bool CanFocusWithoutDesktopSwitch(HWND hwnd) {
    if (GetOtherDesktopOpen() == OtherDesktopOpen::Switch) {
        return true;
    }
    return IsOnCurrentDesktop(hwnd);
}

static bool ReadDesktopIdFromReg(const WCHAR* key, GUID* out) {
    DWORD cb = sizeof(GUID);
    LSTATUS res = RegGetValueW(HKEY_CURRENT_USER, key, L"CurrentVirtualDesktop", RRF_RT_REG_BINARY, nullptr, out, &cb);
    return res == ERROR_SUCCESS && cb == sizeof(GUID) && !IsEqualGUID(*out, GUID{});
}

// The desktop the user is looking at, from the shell's registry value: Windows 11
// keeps it under VirtualDesktops, Windows 10 under SessionInfo\<session>. The
// foreground window's desktop is the fallback (the value can be missing until
// the user first switches desktops).
static bool GetCurrentDesktopId(ISumatraVirtualDesktopManager* vdm, GUID* out) {
    if (ReadDesktopIdFromReg(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops", out)) {
        return true;
    }
    DWORD sessionId = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &sessionId)) {
        TempWStr key =
            ToWStrTemp(fmt("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo\\%d\\VirtualDesktops",
                           (int)sessionId));
        if (ReadDesktopIdFromReg(key.s, out)) {
            return true;
        }
    }
    HWND fg = GetForegroundWindow();
    if (fg && SUCCEEDED(vdm->GetWindowDesktopId(fg, out)) && !IsEqualGUID(*out, GUID{})) {
        return true;
    }
    return false;
}

// "{GUID}"; empty for the null GUID
static TempStr DesktopIdToStrTemp(const GUID& id) {
    if (IsEqualGUID(id, GUID{})) {
        return {};
    }
    WCHAR buf[40];
    if (StringFromGUID2(id, buf, dimofi(buf)) == 0) {
        return {};
    }
    return ToUtf8Temp(WStr(buf));
}

// The desktop the user is looking at; empty when the shell can't tell.
TempStr GetCurrentDesktopIdTemp(ISumatraVirtualDesktopManager* vdm) {
    GUID id{};
    if (!vdm || !GetCurrentDesktopId(vdm, &id)) {
        return {};
    }
    return DesktopIdToStrTemp(id);
}

// Under OpenOnOtherDesktop = move, pull hwnd onto the user's current virtual
// desktop so focusing it won't switch desktops. False in the other modes.
bool BringToCurrentDesktop(HWND hwnd) {
    if (GetOtherDesktopOpen() != OtherDesktopOpen::Move) {
        return false;
    }
    ISumatraVirtualDesktopManager* vdm = CreateVirtualDesktopManager();
    if (!vdm) {
        return false;
    }
    GUID id{};
    bool ok = GetCurrentDesktopId(vdm, &id) && SUCCEEDED(vdm->MoveWindowToDesktop(hwnd, id));
    vdm->Release();
    logf("BringToCurrentDesktop: %s, hwnd: 0x%p\n", ok ? StrL("ok") : StrL("failed"), hwnd);
    return ok;
}

// the virtual desktop hwnd is on, as "{GUID}". Empty when the shell can't
// tell (no manager, hidden window).
TempStr GetWindowDesktopIdTemp(ISumatraVirtualDesktopManager* vdm, HWND hwnd) {
    if (!vdm || !hwnd) {
        return {};
    }
    GUID id{};
    if (FAILED(vdm->GetWindowDesktopId(hwnd, &id))) {
        return {};
    }
    return DesktopIdToStrTemp(id);
}

// puts hwnd on the virtual desktop a session saved it on. False when that
// desktop is gone or there's no manager: the window stays where it is.
bool MoveWindowToVirtualDesktop(ISumatraVirtualDesktopManager* vdm, HWND hwnd, Str desktopId) {
    if (!vdm || !hwnd || len(desktopId) == 0) {
        return false;
    }
    GUID id{};
    if (FAILED(CLSIDFromString(desktopId, &id))) {
        logf("MoveWindowToVirtualDesktop: invalid desktop id '%s'\n", desktopId);
        return false;
    }
    HRESULT hr = vdm->MoveWindowToDesktop(hwnd, id);
    bool ok = SUCCEEDED(hr);
    logf("MoveWindowToVirtualDesktop: %s, hwnd: 0x%p, desktop: %s, hr: 0x%x\n", ok ? StrL("ok") : StrL("failed"), hwnd,
         desktopId, (int)hr);
    return ok;
}

#endif // OS_WIN

// next openable file after the current tab's path (no wrap), or empty if none.
// outN/outM are 1-based index of the next file and total count when non-null.
TempStr PeekNextFileInFolderTemp(MainWindow* win, int* outN, int* outM) {
    if (outN) {
        *outN = 0;
    }
    if (outM) {
        *outM = 0;
    }
    if (!win || win->IsCurrentTabAbout() || !CanAccessDisk() || gPluginMode) {
        return {};
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || len(tab->filePath) == 0) {
        return {};
    }
    Str path = tab->filePath;
    StrVec* files = GetNextPrevFilesReady(path);
    if (!files) {
        return {}; // listing still running; hint is shown when it finishes
    }
    int nFiles = len(*files);
    if (nFiles < 2) {
        return {};
    }
    int idx = files->Find(path);
    if (idx < 0 || idx + 1 >= nFiles) {
        return {}; // no wrap: already last
    }
    Str next = files->At(idx + 1);
    if (!file::Exists(next)) {
        return {};
    }
    if (outN) {
        *outN = idx + 2; // 1-based index of the next file
    }
    if (outM) {
        *outM = nFiles;
    }
    return str::DupTemp(next);
}

// Map a Windows virtual key to a portable selection extend (unit, delta).
// Returns false if the key is not a selection-extend key.
bool TextSelectExtendFromVk(int key, TextSelectUnit& unit, int& delta) {
    unit = TextSelectUnit::Glyph;
    delta = 0;
    switch (key) {
        case VK_LEFT:
            delta = -1;
            return true;
        case VK_RIGHT:
            delta = 1;
            return true;
        case VK_UP:
            unit = TextSelectUnit::Line;
            delta = -1;
            return true;
        case VK_DOWN:
            unit = TextSelectUnit::Line;
            delta = 1;
            return true;
        default:
            return false;
    }
}

void ToggleFullScreen(MainWindow* win, bool presentation) {
    bool enterFullScreen = presentation ? !win->InPresentation() : !win->IsFullScreen();

    if (win->IsFullScreenOrPresentation()) {
        ExitFullScreen(win);
    } else {
        RememberDefaultWindowPosition(win);
    }

    if (enterFullScreen && (!presentation || win->IsDocLoaded())) {
        EnterFullScreen(win, presentation);
    }
}

// A URL can only carry so much text, and quietly sending less than the user
// selected looks like the service ignored half the request (discussion #5900).
void NotifyUrlSelectionTruncated(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    NotificationCreateArgs args;
    args.win = tab->win;
    args.tab = tab;
    args.warning = true;
    args.timeoutMs = kNotif5SecsTimeOut;
    args.msg = Tr("Selection was too long for a URL and was shortened.");
    ShowNotification(args);
}

// Reopens the last closed tab, or all the tabs of the last closed window in
// their order, in a window of their own unless this one has no documents.
void ReopenLastClosedFile(MainWindow* win) {
    ClosedDocuments* closed = PopRecentlyClosed();
    if (!closed) {
        return;
    }
    defer {
        delete closed;
    };
    if (!closed->isWindow) {
        logf("ReopenLastClosedFile: '%s'\n", closed->paths[0]);
        LoadDocument(win, closed->paths[0]);
        return;
    }

    int n = len(closed->paths);
    logf("ReopenLastClosedFile: window with %d documents\n", n);
    MainWindow* target = win;
    if (!OS_WASM && HasOpenedDocuments(win)) {
        target = CreateAndShowMainWindow(nullptr);
    }
    if (!target) {
        return;
    }
    for (int i = 0; i < n; i++) {
        LoadDocument(target, closed->paths[i]);
    }
    if (!IsMainWindowValid(target)) {
        return;
    }
    // by path: the window can have a Home tab before the documents
    Str activePath = closed->paths[closed->activeIdx];
    for (WindowTab* tab : target->Tabs()) {
        if (str::Eq(tab->filePath, activePath)) {
            TabsSelect(target, target->GetTabIdx(tab));
            break;
        }
    }
}

// Remembers a window's documents, in tab order, for Reopen Last Closed.
void RememberClosedWindow(MainWindow* win) {
    StrVec paths;
    int activeIdx = 0;
    WindowTab* current = win->CurrentTab();
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsNonDocumentTab() || len(tab->filePath) == 0) {
            continue;
        }
        if (tab == current) {
            activeIdx = len(paths);
        }
        paths.Append(tab->filePath);
    }
    RememberRecentlyClosedWindow(paths, activeIdx);
}

// Enter the requested mode even when the window is in the other fullscreen
// mode, as command-line and DDE requests require.
void SwitchToFullScreen(MainWindow* win, bool presentation) {
    if (presentation ? win->IsFullScreen() : win->InPresentation()) {
        ExitFullScreen(win);
    }
    EnterFullScreen(win, presentation);
}

#if OS_WIN

// Windows blocks messages from a normal process to an elevated window. Give
// each elevation its own reuse target for the same executable and profile (#6819).
TempStr InstanceMappingNameTemp(bool elevated) {
    TempStr combinedPath = str::JoinTemp(GetSelfExePathTemp(), StrL("|"), GetAppDataDirTemp());
    str::ToLowerInPlace(combinedPath);
    u32 hash = MurmurHash2(combinedPath);
    return fmt(elevated ? "SumatraPDF-%08x-elevated" : "SumatraPDF-%08x-normal", hash);
}

// Both targets share the saved session. Only the first should restore it.
bool IsInstanceRunningAtOtherElevation() {
    TempStr name = InstanceMappingNameTemp(!IsProcessRunningElevated());
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, CWStrTemp(name));
    if (!mapping) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    CloseHandle(mapping);
    return true;
}

// Send just the path + newWindow flag to an already-running SumatraPDF via
// WM_COPYDATA. Receiver (OnCopyData) handles it asynchronously so this
// SendMessageW returns fast. Returns true if the message was handled.
static bool SendOpenFileToExistingInstance(HWND targetHwnd, Str fullPath, u32 newWindow) {
    size_t pathLen = (size_t)len(fullPath);
    size_t cbData = sizeof(SumatraOpenCopyData) + pathLen + 1;
    auto* payload = (SumatraOpenCopyData*)malloc(cbData);
    if (!payload) {
        return false;
    }
    payload->newWindow = newWindow;
    char* dst = (char*)(payload + 1);
    if (pathLen > 0) {
        memcpy(dst, fullPath.s, pathLen);
    }
    dst[pathLen] = 0;
    COPYDATASTRUCT cds = {kCopyDataOpen, (DWORD)cbData, payload};
    LRESULT res = SendMessageW(targetHwnd, WM_COPYDATA, 0, (LPARAM)&cds);
    free(payload);
    return res != 0;
}

bool SendOpenFilesToExistingInstance(HWND targetHwnd, StrVec& paths, u32 newWindow) {
    size_t cbData = sizeof(SumatraOpenManyCopyData);
    for (Str path : paths) {
        cbData += (size_t)path.len + 1;
    }
    if (cbData > MAXDWORD) {
        return false;
    }

    u8* payload = (u8*)malloc(cbData);
    if (!payload) {
        return false;
    }
    auto* data = (SumatraOpenManyCopyData*)payload;
    data->newWindow = newWindow;
    data->pathCount = (u32)len(paths);
    u8* dst = payload + sizeof(*data);
    for (Str path : paths) {
        memcpy(dst, path.s, (size_t)path.len);
        dst += path.len;
        *dst++ = 0;
    }
    COPYDATASTRUCT cds = {kCopyDataOpenMany, (DWORD)cbData, payload};
    LRESULT res = SendMessageW(targetHwnd, WM_COPYDATA, 0, (LPARAM)&cds);
    free(payload);
    return res != 0;
}

#endif // OS_WIN

// Windows keeps a file type's perceived type in the registry; elsewhere
// it comes from a short list of extensions
static TempStr PerceivedTypeTemp(Str path) {
    TempStr ext = path::GetExtTemp(path);
#if OS_WIN
    return ReadRegStrTemp(HKEY_CLASSES_ROOT, ext, StrL("PerceivedType"));
#else
    static SeqStrings audioExts = ".mp3\0.wav\0.ogg\0.oga\0.flac\0.m4a\0.aac\0.opus\0.wma\0.mid\0.midi\0";
    static SeqStrings videoExts = ".mp4\0.m4v\0.mkv\0.webm\0.avi\0.mov\0.mpg\0.mpeg\0.wmv\0.ogv\0";
    TempStr extLower = str::DupTemp(ext);
    str::ToLowerInPlace(extLower);
    if (SeqStrIndex(audioExts, extLower) >= 0) {
        return str::DupTemp(StrL("audio"));
    }
    if (SeqStrIndex(videoExts, extLower) >= 0) {
        return str::DupTemp(StrL("video"));
    }
    return {};
#endif
}

// lets the shell open a file of any supported perceived type
// in the default application for opening such files
bool OpenFileExternally(Str path) {
    if (!CanAccessDisk() || gPluginMode) {
        return false;
    }

    // check if this file's perceived type is allowed
    TempStr perceivedType = PerceivedTypeTemp(path);
    // since we allow following hyperlinks, also allow opening local webpages
    if (str::EndsWithI(path, StrL(".htm")) || str::EndsWithI(path, StrL(".html")) ||
        str::EndsWithI(path, StrL(".xhtml"))) {
        perceivedType = str::DupTemp(StrL("webpage"));
    }
    str::ToLowerInPlace(perceivedType);
    if (gAllowedFileTypes.Contains(StrL("*"))) {
        /* allow all file types (not recommended) */;
    } else if (len(perceivedType) == 0 || !gAllowedFileTypes.Contains(perceivedType)) {
        return false;
    }

    // TODO: only do this for trusted files (cf. IsUntrustedFile)?
    return LaunchFileShell(path);
}

// the page each file's thumbnail was made from in this run, to not make it
// again when a document is closed where it was; only touched on the UI thread
static Vec<Str> gThumbnailPagePaths;
static Vec<int> gThumbnailPages;

static int ThumbnailPageOf(Str path) {
    for (int i = 0; i < len(gThumbnailPagePaths); i++) {
        if (str::EqI(gThumbnailPagePaths[i], path)) {
            return gThumbnailPages[i];
        }
    }
    return 0;
}

static void RememberThumbnailPage(Str path, int pageNo) {
    for (int i = 0; i < len(gThumbnailPagePaths); i++) {
        if (str::EqI(gThumbnailPagePaths[i], path)) {
            gThumbnailPages[i] = pageNo;
            return;
        }
    }
    VecAppend(gThumbnailPagePaths, str::Dup(path));
    VecAppend(gThumbnailPages, pageNo);
}

void CreateThumbnailForFile(MainWindow* win, FileState* ds) {
    if (!ds || !ShouldSaveThumbnail(ds) || IsBrowserCapturedThumbnail(ds->filePath)) {
        return;
    }

    // don't create thumbnails for password protected documents
    // (unless we're also remembering the decryption key anyway)
    if (win->IsDocLoaded()) {
        auto* model = win->AsFixed();
        if (model) {
            auto* engine = model->GetEngine();
            bool withPwd = engine->isPasswordProtected;
            Str decrKey = engine->decryptionKey;
            if (withPwd && len(decrKey) == 0) {
                RemoveThumbnail(ds);
                return;
            }
            // save decryption key to file history so the thumbnail thread can use it
            if (decrKey && !str::Eq(ds->decryptionKey, decrKey)) {
                str::ReplaceWithCopy(&ds->decryptionKey, decrKey);
            }
        }
    }

    // render page 1 of the engine we already have rather than open the file
    // again: a PostScript or DVI conversion, an ebook layout or an archive
    // extraction, done twice. Engines render from several threads anyway. The
    // ref keeps it alive for the thread even if the tab closes first.
    EngineBase* shared = nullptr;
    DisplayModel* dm = win->IsDocLoaded() ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine && str::Eq(engine->FilePath(), ds->filePath)) {
        engine->AddRef();
        shared = engine;
    }
    CreateThumbnailFromFileAsync(ds, shared, ThumbnailPageForFileState(ds));
}

// ThumbnailsType lastread: the page of the file history entry, 1 for a
// bookmark of a reflowable document (its pages depend on the layout)
int ThumbnailPageForFileState(FileState* fs) {
    if (!fs || !ThumbnailsShowLastRead()) {
        return 1;
    }
    StoredPagePos pos = ParseStoredPagePos(fs->pageNo);
    return len(pos.bookmark) > 0 ? 1 : std::max(pos.pageNo, 1);
}

// A document is being closed and ThumbnailsType is lastread: make its thumbnail
// from the page it was left at. Called before the controller is deleted. The
// engine is ref'd for the thumbnail thread. Not when the app is exiting: the
// process is going away, the next open of the file makes it again
void RefreshThumbnailOnClose(DocController* ctrl, bool skipHistory) {
    if (!ctrl || skipHistory || gAppQuitting || gDontSaveSettings || !ThumbnailsShowLastRead() ||
        !gSettings->showStartPage) {
        return;
    }
    DisplayModel* dm = ctrl->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || ctrl->HasChapters()) {
        return;
    }
    FileState* fs = FileHistoryFindByPath(ctrl->GetFilePath());
    if (!fs || !str::Eq(engine->FilePath(), fs->filePath) || !ShouldRefreshThumbnail(fs) ||
        IsBrowserCapturedThumbnail(fs->filePath)) {
        return;
    }
    if (engine->isPasswordProtected && len(engine->decryptionKey) == 0) {
        return;
    }
    int pageNo = std::clamp(ctrl->CurrentPageNo(), 1, std::max(engine->PageCount(), 1));
    if (pageNo == ThumbnailPageOf(fs->filePath)) {
        return;
    }
    if (len(engine->decryptionKey) > 0 && !str::Eq(fs->decryptionKey, engine->decryptionKey)) {
        str::ReplaceWithCopy(&fs->decryptionKey, engine->decryptionKey);
    }
    engine->AddRef();
    CreateThumbnailFromFileAsync(fs, engine, pageNo);
}

void DeleteCurrentFileAndOpenNext(MainWindow* win) {
    if (!CanAccessDisk() || !win->IsDocLoaded() || gPluginMode) {
        return;
    }
    Str path = str::Dup(win->ctrl->GetFilePath());
    // this happens e.g. for embedded documents and directories
    if (len(path) == 0 || !file::Exists(path)) {
        str::Free(path);
        return;
    }
    OpenNextPrevFileInFolder(win, true, path);
    str::Free(path);
}

// fullscreen has a mode of its own
static void SetToolbarModeForWindow(MainWindow* win, int mode) {
    if (win->IsFullScreen()) {
        SetFullscreenToolbarMode(mode);
    } else {
        SetToolbarMode(mode);
    }
    for (MainWindow* w : gWindows) {
        ShowOrHideToolbar(w);
        ToolbarModeApplied(w);
    }
    // overlay looks like hide until the mouse goes to the top (#6714); a
    // second change replaces it, like a change of zoom or view
    NotificationCreateArgs args;
    args.groupId = kNotifZoomOrView;
    args.timeoutMs = 2000;
    args.win = win;
    args.msg = ToolbarModeCommandNameTemp(mode);
    ShowNotification(args);
    ScheduleSaveSettings();
}

void OnMenuViewShowHideToolbar(MainWindow* win) {
    int mode = ToolbarModeForWindow(win);
    int next = kToolbarShow;
    if (!win->IsFullScreen() && win->IsCurrentTabAbout()) {
        // overlay looks like hide there
        next = mode == kToolbarHide ? kToolbarShow : kToolbarHide;
    } else if (mode == kToolbarShow) {
        next = kToolbarOverlay;
    } else if (mode == kToolbarOverlay) {
        next = kToolbarHide;
    }
    SetToolbarModeForWindow(win, next);
}

// Unconditionally delete all local copies of comic-book archives that were
// cached under <data>/cbx-cache/ when opening them from a network drive.
// Safe to call with no open document; open documents may still hold a lock
// on a cache file so some deletes can fail (logged).
void DeleteCachedFiles(MainWindow* win) {
    int nDeleted = 0;
    int nFailed = 0;
    TempStr dataDir = GetSumatraDataDirTemp();
    if (len(dataDir) > 0) {
        TempStr cacheDir = path::JoinTemp(dataDir, StrL("cbx-cache"));
        if (path::GetType(cacheDir) == path::Type::Dir) {
            DirIter di{cacheDir};
            di.includeFiles = true;
            di.includeDirs = false;
            for (DirIterEntry* de : di) {
                TempStr sizeStr = str::FormatSizeShortTemp(de->size);
                if (file::Delete(de->filePath)) {
                    nDeleted++;
                    logf("DeleteCachedFiles: deleted '%s' (%s)\n", de->filePath, sizeStr);
                } else {
                    nFailed++;
                    logf("DeleteCachedFiles: failed to delete '%s' (%s)\n", de->filePath, sizeStr);
                }
            }
            // remove the (now empty, or residual) cache directory itself
            if (nFailed == 0) {
                dir::RemoveAll(cacheDir);
            }
        }
    }
    logf("DeleteCachedFiles: deleted %d, failed %d\n", nDeleted, nFailed);
    if (!win) {
        return;
    }
    TempStr msg;
    if (nDeleted == 0 && nFailed == 0) {
        msg = fmt("%s", Tr("No cached comic book files."));
    } else if (nFailed == 0) {
        msg = fmt(Tr("Deleted %d cached comic book files.").s, nDeleted);
    } else {
        msg = fmt(Tr("Deleted %d cached comic book files, %d failed.").s, nDeleted, nFailed);
    }
    ShowTemporaryNotification(win, msg, kNotif5SecsTimeOut);
}

// Before pages are inserted or removed in place: drop the selection and stop
// renders and searches, which hold page numbers
static void StopPageNumberUsers(WindowTab* tab) {
    MainWindow* win = tab->win;
    DeleteOldSelectionInfo(win, true);
    AbortFinding(win, true);
    if (gRenderCache) {
        gRenderCache->CancelRenderingBlocking(tab->AsFixed());
    }
}

// also finish the edits under way: they write to the pages
static void PreparePageCountChange(WindowTab* tab) {
    MainWindow* win = tab->win;
    EndFreeTextInPlaceEdit(true);
    CommitFormFieldEdit(true);
    CancelAnnotationPlacement(win);
    CancelDrag(win);
    // page numbers and content the edit mode found are about to change
    ContentEditForgetPages(win);
    SetSelectedAnnotation(tab, nullptr);
    StopPageNumberUsers(tab);
}

// After: lay out the pages again, scrolled to ss (taken before the change), and
// show the new numbering everywhere
static void FinishPageCountChange(WindowTab* tab, const ScrollState& ss) {
    DisplayModel* dm = tab->AsFixed();
    if (gRenderCache) {
        gRenderCache->CancelRenderingBlocking(dm);
        gRenderCache->FreeForDisplayModel(dm);
    }
    dm->ReloadPages(ss);
    ContentEditForgetPages(tab->win);
    // the pages measured are not the pages there are
    dm->RestartTrimScanIfNeeded(true);
    // bookmarks moved with their pages
    dm->cb->TocChanged(dm);
    RefreshAnnotationLists(tab);
    NotifyAnnotationsChanged(tab);
}

// A blank page after the current one, as big as it. Undo takes it out
void InsertBlankPageInTab(WindowTab* tab) {
    DisplayModel* dm = tab && tab->win ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || !EngineMupdfIsPdf(engine) || !EngineSupportsAnnotations(engine)) {
        return;
    }
    MainWindow* win = tab->win;
    int pageNo = dm->CurrentPageNo();
    PreparePageCountChange(tab);
    ScrollState ss = dm->GetScrollState();
    if (!EngineMupdfInsertBlankPage(engine, pageNo)) {
        ShowWarningNotification(win, Tr("Failed to insert a page"), kNotif5SecsTimeOut);
        MainWindowRerender(win);
        return;
    }
    FinishPageCountChange(tab, ss);
    dm->GoToPage(pageNo + 1, true);
    ToolbarUpdateStateForWindow(win, true);
    MainWindowRerender(win, true);
}

// The pages of the PDF at path, after the current page. Undo takes them out
void InsertPdfPagesInTab(WindowTab* tab, Str path) {
    DisplayModel* dm = tab && tab->win ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || !EngineMupdfIsPdf(engine) || !EngineSupportsAnnotations(engine) || len(path) == 0) {
        return;
    }
    MainWindow* win = tab->win;
    int pageNo = dm->CurrentPageNo();
    PreparePageCountChange(tab);
    ScrollState ss = dm->GetScrollState();
    bool needsPassword = false;
    int n = EngineMupdfInsertPdfPages(engine, pageNo, path, &needsPassword);
    if (n == 0) {
        Str fileName = path::GetBaseNameTemp(path);
        TempStr msg = needsPassword ? fmt(Tr("Can't insert pages from '%s': it is password protected").s, fileName)
                                    : fmt(Tr("Can't insert pages from '%s'").s, fileName);
        ShowWarningNotification(win, msg, kNotif5SecsTimeOut);
        MainWindowRerender(win);
        return;
    }
    FinishPageCountChange(tab, ss);
    dm->GoToPage(pageNo + 1, true);
    ToolbarUpdateStateForWindow(win, true);
    MainWindowRerender(win, true);
}

// Turns the current page by degrees (positive: clockwise) in the PDF, not just
// in the view. Undo turns it back
void RotatePageInTab(WindowTab* tab, int degrees) {
    DisplayModel* dm = tab && tab->win ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || !EngineMupdfIsPdf(engine) || !EngineSupportsAnnotations(engine)) {
        return;
    }
    MainWindow* win = tab->win;
    int pageNo = dm->CurrentPageNo();
    PreparePageCountChange(tab);
    ScrollState ss = dm->GetScrollState();
    Vec<Annotation*> removed;
    bool ok = EngineMupdfRotatePage(engine, pageNo, degrees, removed);
    for (Annotation* a : removed) {
        DeleteAnnotationFromUI(a);
    }
    if (!ok) {
        ShowWarningNotification(win, Tr("Failed to rotate the page"), kNotif5SecsTimeOut);
        MainWindowRerender(win);
        return;
    }
    FinishPageCountChange(tab, ss);
    dm->GoToPage(pageNo, true);
    ToolbarUpdateStateForWindow(win, true);
    MainWindowRerender(win, true);
}

void UndoRedoInTab(WindowTab* tab, bool redo) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    DisplayModel* dm = tab->AsFixed();
    if (!win || !dm) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    UndoDir dir = redo ? UndoDir::Redo : UndoDir::Undo;
    bool can = EngineCanUndoRedo(engine, dir, EngineWait::Wait);
    if (!can) {
        UndoRedoUnavailable(win, redo);
        return;
    }

    // Keep ink, freehand highlighter and eraser active between strokes.
    // A pen's eraser end can be erasing even when mouseDown is false.
    const AnnotPlacement& p = win->annotPlacement;
    if (!PlacementPenDraws(win) || p.mouseDown || p.erasing) {
        CancelAnnotationPlacement(win);
    }
    CancelDrag(win);
    // the page content the edit mode found is about to change
    ContentEditForgetPages(win);
    SetSelectedAnnotation(tab, nullptr);
    if (gRenderCache) {
        gRenderCache->AbortRendering(dm);
    }
    // the step may insert or remove pages
    bool pagesMayMove = EngineMupdfPageTreeEdited(engine);
    ScrollState ss = dm->GetScrollState();
    if (pagesMayMove) {
        // not PreparePageCountChange(): finishing an edit would add a step to undo
        StopPageNumberUsers(tab);
    }

    Vec<Annotation*> removed;
    bool ok = EngineUndoRedo(engine, dir, removed);
    for (Annotation* a : removed) {
        DeleteAnnotationFromUI(a);
    }
    if (pagesMayMove) {
        // pages may also have turned, which changes their size
        FinishPageCountChange(tab, ss);
    }
    // the wrapper deletes above mark the document modified; the journal knows better
    EngineMupdfRefreshModifiedState(engine);
    if (ok) {
        auto notify = [](DisplayModel* controller) { controller->cb->TocChanged(controller); };
        EngineRefreshPdfBookmarks(engine, MkFunc0<DisplayModel>(notify, dm));
    }
    DeleteOldSelectionInfo(win, true);
    RefreshAnnotationLists(tab);
    NotifyAnnotationsChanged(tab);
    ToolbarUpdateStateForWindow(win, true);
    MainWindowRerender(win, true);
    if (!ok) {
        ShowWarningNotification(win, redo ? Tr("Nothing to redo") : Tr("Nothing to undo"), kNotif5SecsTimeOut);
    }
}

// the tab's document is going away (tab or window closed, another document
// loaded into the tab, exit): remember when, for HomePageSortBy = closed
void MarkTabDocumentClosed(WindowTab* tab) {
    if (!tab || tab->IsNonDocumentTab() || len(tab->filePath) == 0) {
        return;
    }
    FileHistoryMarkFileClosed(tab->filePath);
}

void MarkAllDocumentsClosed() {
    for (MainWindow* win : gWindows) {
        CloseConfigureView(win);
        for (WindowTab* tab : win->Tabs()) {
            MarkTabDocumentClosed(tab);
        }
    }
}

bool HasSettingsFlags(const Flags& flags) {
    return len(flags.inverseSearchCmdLine) > 0 || flags.invertColors || len(flags.globalPrefArgs) > 0 ||
           len(flags.lang) > 0;
}

// the settings options of flags as command-line arguments, for a running
// instance to parse: ng off Windows hands it these instead of a command line
void SettingsFlagsToArgs(const Flags& flags, StrVec& args) {
    if (len(flags.inverseSearchCmdLine) > 0) {
        args.Append(StrL("-inverse-search"));
        args.Append(flags.inverseSearchCmdLine);
    }
    if (flags.invertColors) {
        args.Append(StrL("-invert-colors"));
    }
    if (len(flags.lang) > 0) {
        args.Append(StrL("-lang"));
        args.Append(flags.lang);
    }
    // the option names with their values, as given
    for (Str arg : flags.globalPrefArgs) {
        args.Append(arg);
    }
}

// a launch that handed off to us (ReuseInstance, -reuse-instance) sends its
// settings options here, so -inverse-search etc. aren't lost with it
static void ApplySettingsFlags(Flags& flags) {
    // -pos is for the window the launch would have created, not ours
    flags.windowPos = {};
    if (!HasSettingsFlags(flags)) {
        return;
    }
    UpdateSettings(flags);
    SetCurrentLanguageAndRefreshUI(flags.lang);
    UpdateDocumentColors();
    for (MainWindow* win : gWindows) {
        MainWindowRerender(win, true);
    }
    ScheduleSaveSettings();
}

#if OS_WIN
void ApplySettingsFlagsFromCmdLine(WStr cmdLine) {
    logf("ApplySettingsFlagsFromCmdLine: '%s'\n", ToUtf8Temp(cmdLine));
    Flags flags;
    ParseFlags(GetTempArena(), cmdLine, flags);
    ApplySettingsFlags(flags);
}
#endif

// args as made by SettingsFlagsToArgs()
void ApplySettingsFlagsFromArgs(const StrVec& args) {
    Vec<char*> argv;
    // argv[0], the executable, is skipped
    VecAppend(argv, (char*)"SumatraPDF");
    for (Str arg : args) {
        VecAppend(argv, (char*)CStrTemp(arg));
    }
    Flags flags;
    ParseFlagsArgv(GetTempArena(), len(argv), argv.els, flags);
    ApplySettingsFlags(flags);
}

void UpdateSettings(const Flags& i) {
    ApplyWindowPosFlag(i);
    if (len(i.inverseSearchCmdLine) > 0) {
        str::ReplaceWithCopy(&gSettings->inverseSearchCmdLine, i.inverseSearchCmdLine);
        gSettings->enableTeXEnhancements = true;
    }
    if (i.invertColors) {
        SetDocumentColorsFollowTheme(DocumentColorsFollowTheme::Smart);
    }

    Str arg;
    Str param;
    for (int n = 0; n < len(i.globalPrefArgs); n++) {
        arg = i.globalPrefArgs[n];
        if (str::EqI(arg, StrL("-esc-to-exit"))) {
            gSettings->escToExit = true;
        } else if (str::EqI(arg, StrL("-bgcolor")) || str::EqI(arg, StrL("-bg-color"))) {
            // -bgcolor is for backwards compat (was used pre-1.3)
            // -bg-color is for consistency
            param = i.globalPrefArgs[++n];
            ReplaceColor(gSettings->mainWindowBackground, param);
        } else if (str::EqI(arg, StrL("-set-color-range"))) {
            param = i.globalPrefArgs[++n];
            ReplaceColor(gSettings->fixedPageUI.textColor, param);
            param = i.globalPrefArgs[++n];
            ReplaceColor(gSettings->fixedPageUI.backgroundColor, param);
        } else if (str::EqI(arg, StrL("-fwdsearch-offset"))) {
            param = i.globalPrefArgs[++n];
            gSettings->forwardSearch.highlightOffset = ParseInt(param);
            gSettings->enableTeXEnhancements = true;
        } else if (str::EqI(arg, StrL("-fwdsearch-width"))) {
            param = i.globalPrefArgs[++n];
            gSettings->forwardSearch.highlightWidth = ParseInt(param);
            gSettings->enableTeXEnhancements = true;
        } else if (str::EqI(arg, StrL("-fwdsearch-color"))) {
            param = i.globalPrefArgs[++n];
            ReplaceColor(gSettings->forwardSearch.highlightColor, param);
            gSettings->enableTeXEnhancements = true;
        } else if (str::EqI(arg, StrL("-fwdsearch-permanent"))) {
            param = i.globalPrefArgs[++n];
            gSettings->forwardSearch.highlightPermanent = ParseInt(param);
            gSettings->enableTeXEnhancements = true;
        } else if (str::EqI(arg, StrL("-manga-mode"))) {
            param = i.globalPrefArgs[++n];
            gSettings->comicBookUI.cbxMangaMode = str::EqI(StrL("true"), param) || str::Eq(StrL("1"), param);
        }
    }
    RestoreEnforcedSettings();
}

static void AddUniquePageNo(Vec<int>& pageNos, int pageNo) {
    if (!VecContains(pageNos, pageNo)) {
        VecAppend(pageNos, pageNo);
    }
}

static RectF SelectionRectsUnion(const Vec<RectF>& rects) {
    RectF covered;
    for (const RectF& r : rects) {
        covered = covered.IsEmpty() ? r : covered.Union(r);
    }
    return covered;
}

static MarkupSelection MarkupSelectionForTab(WindowTab* tab) {
    if (!tab || !tab->win->showSelection || !tab->selectionOnPage) {
        return MarkupSelection::None;
    }

    DisplayModel* dm = tab->AsFixed();
    if (!dm || !EngineSupportsAnnotations(dm->GetEngine())) {
        return MarkupSelection::None;
    }
    // underline / squiggly / strike out mark up runs of *text*. Highlight can also
    // fill a Ctrl+drag area (#6467), but not Select All's whole pages.
    if (dm->textSelection && len(dm->textSelection->result) > 0) {
        return MarkupSelection::Text;
    }
    return IsDrawnRectSelection(tab->win) ? MarkupSelection::Rectangle : MarkupSelection::None;
}

MarkupSelection GetMarkupSelection(MainWindow* win) {
    return MarkupSelectionForTab(win ? win->CurrentTab() : nullptr);
}

Annotation* MakeAnnotationsFromSelection(WindowTab* tab, AnnotCreateArgs* args) {
    MarkupSelection selection = MarkupSelectionForTab(tab);
    bool isTextSelection = selection == MarkupSelection::Text;
    bool isHighlightArea = args->annotType == AnnotationType::Highlight && selection == MarkupSelection::Rectangle;
    if (!isTextSelection && !isHighlightArea) {
        return nullptr;
    }

    DisplayModel* dm = tab->AsFixed();
    auto* engine = dm->GetEngine();
    MainWindow* win = tab->win;
    Vec<SelectionOnPage>* s = tab->selectionOnPage;
    Vec<int> pageNos;
    for (auto& sel : *s) {
        int pageNo = sel.pageNo;
        if (!dm->ValidPageNo(pageNo)) {
            continue;
        }
        AddUniquePageNo(pageNos, pageNo);
    }
    if (len(pageNos) == 0) {
        return nullptr;
    }

    if (args->setContentToSelection) {
        bool isTextOnlySelection = false;
        args->content = GetSelectedTextTemp(tab, StrL("\r\n"), isTextOnlySelection);
    }

    Annotation* annot = nullptr;
    Vec<Annotation*> created;
    // creating the annotation and setting its quad points are separate journal
    // operations; one gesture must be one undo step (issue #6217)
    EngineMupdfBeginOperation(engine, "Mark up selection");
    defer {
        EngineMupdfEndOperation(engine);
    };
    for (auto pageNo : pageNos) {
        Vec<RectF> rects;
        for (auto& sel : *s) {
            if (pageNo != sel.pageNo) {
                continue;
            }
            VecAppend(rects, sel.rect);
        }
        annot = EngineMupdfCreateAnnotation(engine, pageNo, PointF{}, args);
        if (!annot) {
            // Roll back annots created earlier in this call so we do not leave
            // partial multi-page selections as untracked annotations.
            for (Annotation* a : created) {
                DeleteAnnotationWithoutUI(a);
            }
            return nullptr;
        }
        SetQuadPointsAsRect(annot, rects);
        annot->bounds = GetBounds(annot);
        // Hit testing uses this cache. pdf_bound_annot can miss the quads.
        RectF covered = SelectionRectsUnion(rects);
        if (!covered.IsEmpty() && (annot->bounds.IsEmpty() || annot->bounds.Intersect(covered).IsEmpty())) {
            annot->bounds = covered;
        }
        VecAppend(created, annot);
    }

    // copy selection to clipboard so that user can use Ctrl-V to set contents
    if (args->copyToClipboard) {
        CopySelectionToClipboard(win);
    }
    // callers refresh lists and rerender; doing it here too aborted and redid the page render
    return annot;
}

// looks through the file history and removes entries for files that no
// longer exist on disk. Done synchronously on the main thread for simplicity.
void RemoveDeletedFilesFromHistory(MainWindow* win) {
    if (!win || !FileHistoryStates()) {
        return;
    }
    int nRemoved = 0;
    Vec<FileState*>* states = FileHistoryStates();
    // iterate from the end because removing changes indices
    for (int i = len(*states) - 1; i >= 0; i--) {
        FileState* fs = (*states)[i];
        Str path = fs->filePath;
        if (len(path) == 0) {
            continue;
        }
        // Skip only when we can't tell deleted from "drive is away": an
        // unplugged USB or offline share. A present removable / mapped
        // volume with a missing file is safe to drop (fixes #5970).
        if (!path::IsOnAvailableDrive(path)) {
            logf("RemoveDeletedFilesFromHistory: skip (volume not present) '%s'\n", path);
            continue;
        }
        if (DocumentPathExists(path)) {
            continue;
        }
        // don't remove a file that's currently open in some tab
        if (FindTabByFilePath(path)) {
            continue;
        }
        logf("RemoveDeletedFilesFromHistory: removed '%s'\n", path);
        DeleteThumbnailForFile(path);
        // drops the home page layout cache, which points at fs
        FileHistoryRemove(fs);
        DeleteFileState(fs);
        nRemoved++;
    }

    if (nRemoved > 0) {
        ScheduleSaveSettings();
        MaybeRedrawHomePage();
    }
    TempStr msg = fmt(Tr("Deleted files removed from history: %d").s, nRemoved);
    ShowTemporaryNotification(win, msg, kNotif5SecsTimeOut);
}

void ApplyRedactionsInTab(WindowTab* tab) {
    MainWindow* win = tab ? tab->win : nullptr;
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!win || !dm) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    CancelAnnotationPlacement(win);
    CancelDrag(win);

    if (!EngineHasRedactMarks(engine)) {
        ShowTemporaryNotification(win, Tr("No redaction marks to apply"));
        return;
    }
    if (gRenderCache) {
        gRenderCache->AbortRendering(dm);
    }
    SetSelectedAnnotation(tab, nullptr);
    // redaction rewrites the page content
    ContentEditForgetPages(win);

    Vec<Annotation*> deleted;
    bool ok = EngineMupdfApplyRedactions(engine, deleted);
    for (Annotation* a : deleted) {
        DeleteAnnotationFromUI(a);
    }
    DeleteOldSelectionInfo(win, true);
    RefreshAnnotationLists(tab);
    ToolbarUpdateStateForWindow(win, true);
    if (!ok) {
        ShowWarningNotification(win, Tr("Failed to apply redactions"), kNotif5SecsTimeOut);
        return;
    }
    MainWindowRerender(win);
    ShowTemporaryNotification(win, Tr("Redactions applied."), kNotif5SecsTimeOut);
}

// the values of the Scrollbars setting, in ScrollbarMode order
SeqStrings gScrollbarModeNames = "windows\0smart\0overlay\0hidden\0";

// in plugin mode, the window's frame isn't drawn and closing and
// fullscreen are disabled, so that SumatraPDF can be displayed
// embedded (e.g. in a web browser)
Str gPluginURL; // owned by Flags in WinMain

#if OS_WIN

void SendMyselfDDE(Str cmdA, HWND targetHwnd) {
    TempWStr cmd = ToWStrTemp(cmdA);
    if (targetHwnd) {
        // try WM_COPYDATA first, as that allows targetting a specific window
        size_t cbData = (size_t)(len(cmd) + 1) * sizeof(WCHAR);
        COPYDATASTRUCT cds = {kCopyDataDdeW, (DWORD)cbData, (void*)cmd.s};
        LRESULT res = SendMessageW(targetHwnd, WM_COPYDATA, 0, (LPARAM)&cds);
        if (res) {
            return;
        }
        // fall-through to DDEExecute if wasn't handled
    }
    DDEExecute(WStr((WCHAR*)kSumatraDdeServer), WStr((WCHAR*)kSumatraDdeTopic), cmd);
}

// Returns true if the only thing the caller wants is to open a file (no
// goto-page, no forward search, no view overrides, etc.). In that case we
// can use the cheaper kCopyDataOpen fast path instead of building a DDE
// grammar string and blocking the caller in SendMessageW while the
// receiver loads the document.
bool IsSimpleOpenCase(const Flags& i, bool isFirstWin) {
    if (!isFirstWin) {
        return true; // extras only apply to the first window
    }
    if (i.namedDest || i.pageNumber > 0) {
        return false;
    }
    if (i.startView != DisplayMode::Automatic || i.startZoom != kInvalidZoom) {
        return false;
    }
    if (i.startScroll.x != -1 && i.startScroll.y != -1) {
        return false;
    }
    if (i.forwardSearchOrigin && i.forwardSearchLine) {
        return false;
    }
    if (i.search) {
        return false;
    }
    if (i.enterPresentation || i.enterFullScreen) {
        return false;
    }
    return true;
}

// delegate file opening to a previously running instance by sending a DDE message
void OpenUsingDDE(HWND targetHwnd, Str path, Flags& i, bool isFirstWin) {
    TempStr fullPath = path::NormalizeTemp(path);

    u32 newWindow = 0;
    if (i.inNewWindow) {
        // 2 forces opening a new window
        newWindow = 2;
    }

    // Common case: Explorer double-clicks a file while SumatraPDF is already
    // running (reuseInstance). Use the simpler kCopyDataOpen format; the
    // receiver loads async so Explorer's child SumatraPDF process can exit
    // instantly instead of blocking on the file load.
    if (targetHwnd && !i.reuseDdeInstance && IsSimpleOpenCase(i, isFirstWin)) {
        if (SendOpenFileToExistingInstance(targetHwnd, fullPath, newWindow)) {
            return;
        }
        // fall through to the DDE grammar path if WM_COPYDATA wasn't handled
    }

    if (i.reuseDdeInstance) {
        targetHwnd = nullptr; // force DDEExecute
    }
    SendMyselfDDE(OpenDdeCmdTemp(fullPath, i, isFirstWin, newWindow), targetHwnd);
}

bool SetupPluginMode(Flags& i) {
    if (!IsWindow(i.hwndPluginParent) || len(i.fileNames) == 0) {
        return false;
    }

    gPluginURL = Str(i.pluginURL);
    if (len(gPluginURL) == 0) {
        gPluginURL = Str(i.fileNames[0]);
    }

    // don't save preferences for plugin windows (and don't allow fullscreen mode)
    // TODO: Perm::DiskAccess is required for saving viewed files and printing and
    //       Perm::InternetAccess is required for crash reports
    // (they can still be disabled through sumatrapdfrestrict.ini or -restrict)
    RestrictPolicies(Perm::SavePreferences | Perm::FullscreenAccess);

    i.reuseDdeInstance = i.exitWhenDone = false;
    gSettings->reuseInstance = false;
    // don't allow tabbed navigation
    gSettings->useTabs = false;
    // always display the toolbar when embedded (as there's no menubar in that case)
    SetToolbarMode(kToolbarShow);
    // never allow esc as a shortcut to quit
    gSettings->escToExit = false;
    // never show the sidebar by default
    gSettings->showToc = false;
    if (DisplayMode::Automatic == gSettings->defaultDisplayModeEnum) {
        // if the user hasn't changed the default display mode,
        // display documents as single page/continuous/fit width
        // (similar to Adobe Reader, Google Chrome and how browsers display HTML)
        gSettings->defaultDisplayModeEnum = DisplayMode::Continuous;
        gSettings->defaultZoomFloat = kZoomFitWidth;
    }
    // use fixed page UI for all document types (so that the context menu always
    // contains all plugin specific entries and the main window is never closed)
    gSettings->chmUI.useFixedPageUI = true;

    // extract some command line arguments from the URL's hash fragment where available
    // see http://www.adobe.com/devnet/acrobat/pdfs/pdf_open_parameters.pdf#nameddest=G4.1501531
    int hashIdx = i.pluginURL ? str::IndexOfChar(i.pluginURL, '#') : -1;
    if (hashIdx >= 0) {
        TempStr args = str::DupTemp(Str(i.pluginURL.s + hashIdx + 1));
        str::TransCharsInPlace(args, StrL("#"), StrL("&"));
        StrVec parts;
        Split(&parts, args, StrL("&"), true);
        for (int k = 0; k < len(parts); k++) {
            Str part = parts[k];
            Str pageArg = part;
            int pageNo;
            if (str::TrimPrefixI(pageArg, StrL("page=")) && !str::IsNull(str::Parse(pageArg, "%d%$", &pageNo))) {
                i.pageNumber = pageNo;
            } else if ((str::TrimPrefixI(part, StrL("nameddest=")) || !str::ContainsChar(part, '=')) && part) {
                // "nameddest=foo" or a bare fragment with no '='
                i.namedDest = str::Dup(GetPermArena(), part);
            }
        }
    }
    return true;
}

#endif // OS_WIN

void OnFrameKeyB(MainWindow* win, bool isShift) {
    auto* ctrl = win->ctrl;
    bool isSinglePage = IsSingle(ctrl->GetDisplayMode());

    DisplayModel* dm = win->AsFixed();
    if (dm && !isSinglePage) {
        if (dm->UsesAutomaticColumns() || dm->GetLayoutColumns() != 2) {
            // B shifts pairs of pages by going between facing and book view.
            // Book view has no other column counts, so it would lose them
            return;
        }
        bool forward = !isShift;
        int currPage = ctrl->CurrentPageNo();
        bool isVisible = dm->FirstBookPageVisible();
        if (forward) {
            isVisible = dm->LastBookPageVisible();
        }
        if (isVisible) {
            return;
        }

        DisplayMode newMode = DisplayMode::BookView;
        if (IsBookView(ctrl->GetDisplayMode())) {
            newMode = DisplayMode::Facing;
        }
        SwitchToDisplayMode(win, newMode, true);

        if (forward && currPage >= ctrl->CurrentPageNo() && (currPage > 1 || newMode == DisplayMode::BookView)) {
            ctrl->GoToNextPage();
        } else if (!forward && currPage <= ctrl->CurrentPageNo()) {
            win->ctrl->GoToPrevPage();
        }
    } else if (win->InPresentation()) {
        win->ChangePresentationMode(WindowMode::PresentationBlack);
    }
}

// a page (1 is the first) as the home page shows it: ThumbnailsType legacy is
// the top of the page as wide as the frame, full and lastread the whole page
// scaled to fit the frame
static Pixmap* RenderEngineThumbnail(EngineBase* engine, int pageNo = 1) {
    pageNo = std::clamp(pageNo, 1, std::max(engine->PageCount(), 1));
    RectF pageRect = engine->PageMediabox(pageNo);
    if (pageRect.IsEmpty()) {
        return nullptr;
    }
    pageRect = engine->Transform(pageRect, pageNo, 1.0f, 0);
    Size frame = ThumbnailFrameSize();
    float zoom = (float)frame.dx / pageRect.dx;
    if (ThumbnailsAreFullPage()) {
        zoom = std::min(zoom, (float)frame.dy / pageRect.dy);
    } else {
        pageRect.dy = std::min(pageRect.dy, (float)frame.dy / zoom);
    }
    pageRect = engine->Transform(pageRect, pageNo, 1.0f, 0, true);
    RenderPageArgs args(pageNo, zoom, 0, &pageRect);
    return engine->RenderPage(args);
}

// the cover, or else the first page, of d->filePath; with d->pageNo > 1 that
// page of it. Releases d->engine
static Pixmap* RenderFileThumbnail(CreateThumbnailFromFileData* d) {
    if (IsBrowserCapturedThumbnail(d->filePath)) {
        SafeEngineRelease(&d->engine);
        return nullptr;
    }
    EngineBase* engine = d->engine;
    bool wantsCover = d->pageNo <= 1;
    TempStr cover = wantsCover ? FindCoverImageTemp(d->filePath) : TempStr();
    if (len(cover) > 0) {
        SafeEngineRelease(&d->engine);
        engine = CreateEngineForThumbnail(cover);
    }
    // the cover the book itself declares, which isn't always page 1 of the
    // loaded engine (d->engine)
    bool noSiblingCover = len(cover) == 0;
    if (wantsCover && noSiblingCover && GuessFileTypeFromName(d->filePath, true) == FileType::Epub) {
        Str coverData = EpubCoverImageData(d->filePath);
        EngineBase* coverEngine = len(coverData) > 0 ? CreateEngineImageFromData(coverData) : nullptr;
        str::Free(coverData);
        if (coverEngine) {
            SafeEngineRelease(&d->engine);
            engine = coverEngine;
        }
    }
    if (!engine) {
        SetLoadThreadFileEBookUI(d->fileEBookUI);
        engine = CreateEngineForThumbnail(d->filePath);
        SetLoadThreadFileEBookUI(nullptr);
    }
    if (!engine) {
        return nullptr;
    }
    Pixmap* bmp = RenderEngineThumbnail(engine, d->pageNo);
    engine->Release();
    d->engine = nullptr;
    return bmp;
}

// imageData is a picture of the document (a png, ...), e.g. a screenshot of the browser view
void SetThumbnailFromImage(Str filePath, Str imageData) {
    FileState* fs = FileHistoryFindByPath(filePath);
    if (!fs || !ShouldSaveThumbnail(fs) || len(imageData) == 0) {
        return;
    }
    EngineBase* engine = CreateEngineImageFromData(imageData);
    if (!engine) {
        return;
    }
    Pixmap* bmp = RenderEngineThumbnail(engine);
    engine->Release();
    SetThumbnail(fs, bmp);
}

// thumbnail threads read gSettings and file history, so a settings reload
// waits for them like for load threads; only touched on the UI thread
static int gThumbnailThreadsActive = 0;

bool AreThumbnailThreadsActive() {
    return gThumbnailThreadsActive > 0;
}

static void ThumbnailThreadStarted() {
    gThumbnailThreadsActive++;
    AtomicIntInc(&gDangerousThreadCount);
}

static void ThumbnailThreadFinished() {
    gThumbnailThreadsActive--;
    ReportIf(gThumbnailThreadsActive < 0);
#if !defined(SUMATRA_NG)
    if (gThumbnailThreadsActive == 0) {
        uitask::Post(MkFunc0Void(ReloadDeferredSettings), "ReloadDeferredSettings");
    }
#endif
}

static void CreateThumbnailFromFileDone(CreateThumbnailFromFileData* d) {
    CreateThumbnailFromFileFinish(d);
    ThumbnailThreadFinished();
}

static void CreateThumbnailFromFileThread(CreateThumbnailFromFileData* d) {
    d->bmp = RenderFileThumbnail(d);
    auto fn = MkFunc0<CreateThumbnailFromFileData>(CreateThumbnailFromFileDone, d);
    uitask::Post(fn, "SetThumbnailFromFile");
    AtomicIntDec(&gDangerousThreadCount);
}

// create a thumbnail by loading the file with a temporary engine
// used for lazy-loaded files that don't have a loaded controller
static void CreateThumbnailFromFileAsync(FileState* ds, EngineBase* engine, int pageNo) {
    auto* d = new CreateThumbnailFromFileData();
    d->filePath = str::Dup(ds->filePath);
    d->engine = engine;
    d->pageNo = pageNo;
    d->fileEBookUI = CopyFileEBookUI(ds->eBookUI);
    auto fn = MkFunc0<CreateThumbnailFromFileData>(CreateThumbnailFromFileThread, d);
    ThumbnailThreadStarted();
    RunAsync(fn, StrL("CreateThumbnailFromFile"));
}

static CreateThumbnailFromFileData* NewThumbnailData(FileState* fs) {
    auto* d = new CreateThumbnailFromFileData();
    d->filePath = str::Dup(fs->filePath);
    d->fileEBookUI = CopyFileEBookUI(fs->eBookUI);
    d->pageNo = ThumbnailPageForFileState(fs);
    return d;
}

enum class ThumbnailsToMake {
    All,
    Missing,
};

struct RegenerateThumbnailsData {
    Vec<CreateThumbnailFromFileData*> files;
    ThumbnailsToMake which = ThumbnailsToMake::All;
    int gen = 0;
};

// bumped by each regenerate batch: an older one still running stops, and its
// thumbnails (maybe of the previous ThumbnailsType) are dropped
static AtomicInt gThumbnailBatchGen = 0;

static bool IsThumbnailBatchStale(int gen) {
    return gen != 0 && gen != AtomicIntGet(&gThumbnailBatchGen);
}

// at exit: the batch stops after the file it's at
void StopThumbnailBatch() {
    AtomicIntInc(&gThumbnailBatchGen);
}

// The history entries, in the order the home page shows them. Only copies: the
// thumbnail thread finds out which files still exist, because checking a file on
// a network share that's away waits out a network timeout (#6474)
static RegenerateThumbnailsData* NewRegenerateThumbnailsData(ThumbnailsToMake which) {
    Vec<FileState*> all;
    LOG_UI_BLOCKING_OP("NewRegenerateThumbnailsData (%d history files)", len(all));
    FileHistoryGetHomePageOrder(all);
    auto* data = new RegenerateThumbnailsData();
    data->which = which;
    // an open document's load makes its own thumbnail (CreateThumbnailForFile).
    // The open paths are compared as strings: tabs and history keep a path as it
    // was loaded. FindMainWindowByFile would call path::IsSame, which opens both
    // files, for every history entry and tab: 30 s with 216 tabs and 682 history
    // entries (#6669)
    dict::StrToInt openPaths;
    if (which == ThumbnailsToMake::Missing && gSettings->showStartPage) {
        for (MainWindow* win : gWindows) {
            for (WindowTab* tab : win->Tabs()) {
                if (len(tab->filePath) > 0) {
                    openPaths.Insert(str::ToLowerInPlace(str::DupTemp(tab->filePath)), 1);
                }
            }
        }
    }
    for (FileState* fs : all) {
        if (len(fs->filePath) == 0) {
            continue;
        }
        int unused;
        bool openElsewhere =
            openPaths.Count() > 0 && openPaths.Get(str::ToLowerInPlace(str::DupTemp(fs->filePath)), &unused);
        if (openElsewhere) {
            continue;
        }
        VecAppend(data->files, NewThumbnailData(fs));
    }
    return data;
}

// whether it's in our thumbnail cache, a local folder: cheap to check up front
static bool HasCachedThumbnail(Str path) {
    TempStr thumbPath = GetThumbnailPathTemp(path);
    return len(thumbPath) == 0 || file::Exists(thumbPath);
}

// can be slow: a drive that's away (unplugged, offline share) waits out a timeout
// once, then is known to be away, so the files after it aren't held up
static bool DocumentIsThere(Str path) {
    return path::IsOnAvailableDrive(path) && !path::IsCloudPlaceholder(path) && DocumentPathExists(path);
}

// on the thumbnail thread: drop the files whose thumbnails are cached
static void DropCachedThumbnailFiles(RegenerateThumbnailsData* data) {
    if (data->which != ThumbnailsToMake::Missing) {
        return;
    }
    Vec<CreateThumbnailFromFileData*> missing;
    for (CreateThumbnailFromFileData* d : data->files) {
        if (IsThumbnailBatchStale(data->gen) || HasCachedThumbnail(d->filePath)) {
            delete d;
        } else {
            VecAppend(missing, d);
        }
    }
    data->files = missing;
    ResetTempArena();
}

struct ThumbnailProgress {
    Str name;
    int done = 0;
    int total = 0;
};

// "Creating thumbnail 3 of 12: file.pdf" on every window showing the home page
static void ShowThumbnailProgress(ThumbnailProgress* p) {
    TempStr msg = fmt(Tr("Creating thumbnail %d of %d: %s").s, p->done, p->total, p->name);
    for (MainWindow* win : gWindows) {
        if (!win->IsCurrentTabAbout()) {
            continue;
        }
        NotificationCreateArgs args;
        args.win = win;
        args.groupId = kNotifThumbnailProgress;
        args.corner = NotifCorner::BottomLeft;
        args.plainText = true;
        args.msg = msg;
        ShowNotification(args);
    }
    str::Free(p->name);
    delete p;
}

static void HideThumbnailProgress() {
    for (MainWindow* win : gWindows) {
        RemoveNotificationsForGroup(win, kNotifThumbnailProgress);
    }
}

static void RegenerateThumbnailsDone() {
    HideThumbnailProgress();
    ThumbnailThreadFinished();
}

// renders one file at a time; each finished thumbnail is set and shown on
// the UI thread before the next file starts
static void RegenerateThumbnailsThread(RegenerateThumbnailsData* data) {
    DropCachedThumbnailFiles(data);
    logf("RegenerateThumbnailsThread: %d files\n", len(data->files));
    int total = len(data->files);
    int done = 0;
    for (CreateThumbnailFromFileData* d : data->files) {
        done++;
        if (IsThumbnailBatchStale(data->gen) || !DocumentIsThere(d->filePath)) {
            delete d;
            ResetTempArena();
            continue;
        }
        auto* p = new ThumbnailProgress();
        p->name = str::Dup(path::GetBaseNameTemp(d->filePath));
        p->done = done;
        p->total = total;
        uitask::Post(MkFunc0<ThumbnailProgress>(ShowThumbnailProgress, p), "ThumbnailProgress");
        d->bmp = RenderFileThumbnail(d);
        auto fn = MkFunc0<CreateThumbnailFromFileData>(CreateThumbnailFromFileFinish, d);
        uitask::Post(fn, "SetThumbnailFromFile");
        ResetTempArena();
    }
    uitask::Post(MkFunc0Void(RegenerateThumbnailsDone), "ThumbnailProgressDone");
    delete data;
    DestroyTempArena();
    AtomicIntDec(&gDangerousThreadCount);
}

// a batch started here supersedes the one still running
static void StartRegenerateThumbnails(RegenerateThumbnailsData* data) {
    data->gen = AtomicIntInc(&gThumbnailBatchGen);
    for (CreateThumbnailFromFileData* d : data->files) {
        d->batchGen = data->gen;
    }
    auto fn = MkFunc0<RegenerateThumbnailsData>(RegenerateThumbnailsThread, data);
    ThumbnailThreadStarted();
    RunAsync(fn, StrL("RegenerateThumbnails"));
}

// the cached thumbnails were made for the other ThumbnailsType: drop them and
// re-create those of the files that still exist on a background thread
void OnThumbnailsTypeChanged() {
    logf("OnThumbnailsTypeChanged: '%s'\n", gSettings->thumbnailsType);
    // full and lastread make the same size of png: the cache is emptied anyway
    for (Str p : gThumbnailPagePaths) {
        str::Free(p);
    }
    VecReset(gThumbnailPagePaths);
    VecReset(gThumbnailPages);
    Vec<FileState*>* states = FileHistoryStates();
    if (states) {
        for (FileState* fs : *states) {
            FreePixmap(fs->thumbnail);
            fs->thumbnail = nullptr;
            HomePageThumbnailChanged(fs);
        }
    }
    EmptyThumbnailCacheDirectory();
    MaybeRedrawHomePage();
    if (!HasPermission(Perm::SavePreferences)) {
        return;
    }

    StartRegenerateThumbnails(NewRegenerateThumbnailsData(ThumbnailsToMake::All));
}

// Home-page files that still exist but have no cached thumbnail.
void RegenerateMissingThumbnails() {
    // -for-testing launches constantly and must not render the user's history
    if (gForTesting || gPluginMode || !HasPermission(Perm::SavePreferences)) {
        return;
    }
#if OS_WASM
    // StartThread runs inline, so a batch of renders would freeze startup
    return;
#endif
    auto* data = NewRegenerateThumbnailsData(ThumbnailsToMake::Missing);
    if (len(data->files) == 0) {
        delete data;
        return;
    }
    StartRegenerateThumbnails(data);
}

int SidebarExtraDx(MainWindow* win) {
    int dx = win->sidebarDx;
    if (dx <= 0 && gSettings) {
        dx = gSettings->sidebarDx;
    }
    if (dx <= 0) {
        dx = SidebarNativeDx(win);
    }
    if (dx < kSidebarMinDx) {
        dx = kSidebarMinDx;
    }
    return dx + kSplitterDx;
}

SettingsApplyState GetSettingsApplyState() {
    Settings* p = gSettings;
    SettingsApplyState s;
    s.useTabs = p->useTabs;
    s.showMenubar = p->showMenubar;
    s.disableAntiAlias = p->disableAntiAlias;
    s.chmUseFixedPageUI = p->chmUI.useFixedPageUI;
    s.explorerQuickLook = p->explorerQuickLook;
    s.ebookLayout = EbookLayoutSnapshot();
    s.markdownLayout = WebDocLayoutSnapshot(FileType::Markdown);
    s.htmlLayout = WebDocLayoutSnapshot(FileType::HTML);
    s.aiChatStyle = AIChatStyleSnapshot();
    s.thumbnailsType = str::Dup(p->thumbnailsType);
    return s;
}

void ToggleCaption(CustomCommand* cmd) {
    bool show = GetCommandBoolArg(cmd, kCmdArgState, !gSettings->showCaption);
    if (show != gSettings->showCaption) {
        ToggleSettingsBool(&gSettings->showCaption);
    }
}

TempStr DefaultAppNotificationTemp(const StrVec& missing) {
    constexpr int kMaxDefaultAppLinks = 8;
    str::Builder sb;
    int nShow = std::min(len(missing), kMaxDefaultAppLinks);
    for (int i = 0; i < nShow; i++) {
        if (i > 0) {
            sb.Append(StrL(", "));
        }
        Str ext = missing[i]; // ".pdf"
        // link text without the leading dot: "pdf"
        Str label = (len(ext) > 0 && ext.s[0] == '.') ? Str(ext.s + 1, ext.len - 1) : ext;
        sb.Append(fmt("[%s](CmdFixDefaultApp %s)", label, ext));
    }
    TempStr links = ToStrTemp(sb);
    if (len(missing) > nShow) {
        links = fmt(Tr("%s and %d more").s, links, len(missing) - nShow);
    }
    return fmt(Tr("SumatraPDF is no longer the default app for opening %s. Click a link to fix.").s, links);
}

static void OnDontShowDocErrors(bool checked) {
    gSettings->showDocumentErrors = !checked;
    ScheduleSaveSettings();
}

// the Show Errors window's checkbox, the inverse of ShowDocumentErrors
TextWindowOption DocErrorsWindowOption() {
    TextWindowOption opt;
    opt.labelKey = TrN("Don't show document errors");
    opt.checked = !gSettings->showDocumentErrors;
    opt.onChanged = OnDontShowDocErrors;
    return opt;
}

void ToggleSidebarAutoHide(CustomCommand* cmd) {
    bool on = GetCommandBoolArg(cmd, kCmdArgState, !gSettings->sidebarAutoHide);
    if (on != gSettings->sidebarAutoHide) {
        ToggleSettingsBool(&gSettings->sidebarAutoHide);
    }
}

void CreateThumbnailFromFileFinish(CreateThumbnailFromFileData* d) {
    if (d->bmp && !IsThumbnailBatchStale(d->batchGen)) {
        FileState* fs = FileHistoryFindByPath(d->filePath);
        SetThumbnail(fs, d->bmp);
        d->bmp = nullptr;
        RememberThumbnailPage(d->filePath, d->pageNo);
        MaybeRedrawHomePage();
    }
    delete d;
}

// Research articles vs slides (issue #4055): portrait -> continuous + fit
// width, landscape -> single page + fit page. First open only.
bool ShouldUsePageAspect(Str path) {
    if (!IsPageAspectDisplayMode(gSettings->defaultDisplayMode)) {
        return false;
    }
    FileType ft = GuessFileTypeFromName(path, true);
    return ft == FileType::PDF || ft == FileType::Xps || ft == FileType::DjVu || ft == FileType::PS ||
           ft == FileType::Dvi || ft == FileType::Caj || ft == FileType::Ofd;
}

void OnTemporaryFileNotifClosed(NotificationClosedEvent* ev) {
    // closing it means "don't tell me again"
    if (ev->reason == NotifCloseReason::User) {
        gSettings->temporaryFileShowNotification = false;
        ScheduleSaveSettings();
    }
    RemoveNotification(ev->wnd);
}

// Called on settings reload as well as by the line weight commands.
void ApplyLineWeightSettings() {
    // Level 1 is the off state. Keep an actual stroke width to restore
    // when the user turns weights back on.
    setMinMax(gSettings->lineWeightLevel, 1, 10);
    if (gSettings->lineWeightLevel == 1 && !IsSettingEnforced(&gSettings->lineWeightLevel)) {
        if (!IsSettingEnforced(&gSettings->showLineWeights)) {
            gSettings->showLineWeights = false;
        }
        gSettings->lineWeightLevel = 10;
    }
    int level = gSettings->showLineWeights ? gSettings->lineWeightLevel : 1;
    if (level == GetLineWeightLevel()) {
        return;
    }
    SetLineWeightLevel(level);
    // Invalidate pages cached in background tabs too.
    if (gRenderCache) {
        gRenderCache->BumpDarkModeEpoch();
    }
    for (MainWindow* win : gWindows) {
        MainWindowRerender(win);
    }
}

void ChangeLineWeight(MainWindow* win, int cmdId) {
    if (cmdId == CmdToggleLineWeights) {
        gSettings->showLineWeights = !gSettings->showLineWeights;
    } else {
        // With weights hidden the visible level is 1. Increase starts at 2.
        int level = GetLineWeightLevel();
        int delta = cmdId == CmdIncreaseLineWeight ? 1 : -1;
        int next = std::clamp(level + delta, 1, 10);
        NotificationCreateArgs args;
        args.groupId = kNotifZoomOrView;
        args.timeoutMs = 2000;
        args.win = win;
        args.msg = fmt(Tr("Line weight %d / 10").s, next);
        ShowNotification(args);
        if (next == level) {
            return;
        }
        gSettings->showLineWeights = next > 1;
        if (next > 1) {
            gSettings->lineWeightLevel = next;
        }
    }
    ApplyLineWeightSettings();
    ScheduleSaveSettings();
}
