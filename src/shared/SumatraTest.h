/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

void EnsureTestSettings();
TempStr SynctexResultTemp(Str pdfPath, Str srcPath, int line);
TempStr InverseSearchResultTemp(Str pdfPath, int pageNo, int x, int y);
TempStr SearchResultTemp(Str pdfPath, Str needle, Str password = Str());
enum class FindDirection {
    Forward,
    Backward
};
TempStr FindPageRangeResultTemp(Str pdfPath, Str needle, int first, int last, Str spec = {}, int* exitCodeOut = nullptr,
                                FindDirection dir = FindDirection::Forward);
TempStr DestResultTemp(Str pdfPath, int destNo);
TempStr NamedDestResultTemp(Str pdfPath, Str destName);
TempStr ChmResultTemp(Str chmPath, int* exitCodeOut = nullptr);
TempStr TripleClickLineSelectResultTemp(Str pdfPath, Str clickWord, Str expectedLine, int* exitCodeOut = nullptr);
TempStr ContextMenuSelectionResultTemp(Str word1, Str word2, Str cursorWord, int* exitCodeOut = nullptr);
TempStr ClickClearsSelectionResultTemp(Str word, int* exitCodeOut = nullptr);
TempStr RectSelectionDragResultTemp(Str word, int* exitCodeOut = nullptr);
TempStr DrawRectSelectionResultTemp(Str word, int* exitCodeOut = nullptr);
// double-clicks word1 on page 1, then Ctrl+double-clicks word2: reports
// "ranges=<n> text=<the selected text, ranges joined by |>"
TempStr CtrlDoubleClickWordsResultTemp(Str word1, Str word2, int* exitCodeOut = nullptr);
TempStr TranslateTipTestResultTemp(Str action, int* exitCodeOut = nullptr);
// screen point in the middle of word on page 1, false if it isn't there
bool WordCenterOnScreen(DisplayModel* dm, Str word, Point* ptOut);
// each app: a double-click at pt on the canvas, with Ctrl held if ctrl
void TestDoubleClickAt(MainWindow* win, Point pt, bool ctrl);
// drags the mouse over word; anyText: it doesn't have to be rotated
TempStr RotatedTextMouseDragResultTemp(Str word, int* exitCodeOut = nullptr, bool anyText = false);
TempStr SelectWordEdgesResultTemp(Str word, int pageNo, int* exitCodeOut);
TempStr GoToFindMatchResultTemp(Str word, Str typed, int* exitCodeOut = nullptr);
// zoom: percent, or a virtual zoom such as kZoomFitPage
TempStr ScrollToLinkResultTemp(int minViewportDelta, int* exitCodeOut = nullptr, float zoom = 200);
TempStr GetTocResultTemp(Str path, int* exitCodeOut = nullptr);
TempStr MigrateTabResultTemp(int srcWin, int tabIdx, int dstWin, int* exitCodeOut);
TempStr PageLinksResultTemp(Str path, int pageNo, int* exitCodeOut = nullptr, const PointF* hit = nullptr);
TempStr PageImagesResultTemp(Str path, int pageNo, int* exitCodeOut = nullptr);
TempStr PageCommentsResultTemp(Str path, int pageNo, int* exitCodeOut = nullptr);
TempStr TocNavigateResultTemp(int destNo, int* exitCodeOut = nullptr);
TempStr TocSidebarNavResultTemp(int destNo, int* exitCodeOut = nullptr);
TempStr RenumberSelResultTemp(int layoutChapter, int* exitCodeOut = nullptr);
TempStr DestZoomNavResultTemp(int destNo, int startZoomPerc, int* exitCodeOut = nullptr);
TempStr MarkdownTocNavigateResultTemp(int destNo, int minScrollY, int* exitCodeOut = nullptr);
TempStr MarkdownFollowLinkResultTemp(Str href, bool follow, int* exitCodeOut = nullptr);
TempStr MarkdownServedResultTemp(int* exitCodeOut = nullptr);
TempStr CadEnhanceColorsResultTemp(Str path, int pageNo, int zoomPercent, int* exitCodeOut = nullptr);
TempStr ImageRenderEdgesResultTemp(Str path, int zoomPercent, int clipKind, int* exitCodeOut = nullptr);
TempStr ImageInsertResultTemp(Str pdfPath, Str imagePath, int* exitCodeOut = nullptr);
TempStr PageRenderColorsResultTemp(Str path, int* exitCodeOut = nullptr, int pageNo = 1, int zoomPercent = 100,
                                   RenderTarget target = RenderTarget::Export);
TempStr PageRenderViewPrintResultTemp(Str path, int* exitCodeOut = nullptr);
TempStr ListSigningCertsResultTemp(int* exitCodeOut = nullptr);
TempStr SignDocumentResultTemp(Str pdfPath, Str destPath, Str thumbprint, Str certPath, Str certPassword,
                               Str imagePath = {}, int appearanceFlags = -1, int certifyLevel = 0, int lockFlags = 0,
                               int* exitCodeOut = nullptr);
TempStr CmykImageSaveResultTemp(Str jpegPath, Str tiffPath, int* exitCodeOut = nullptr);
TempStr ImageOrientationResultTemp(Str pdfPath, int pageNo, Str bmpPath = {}, int* exitCodeOut = nullptr);
TempStr ChapterInfoResultTemp(int* exitCodeOut = nullptr);
TempStr GoToLocationResultTemp(int chapter, int page, int* exitCodeOut = nullptr);
TempStr HiddenTabGoToPageResultTemp(int* exitCodeOut = nullptr);
TempStr SeedTextSelectionResultTemp(int pageNo, int* exitCodeOut = nullptr);
TempStr RenderSelectionsResultTemp(int* exitCodeOut = nullptr);
TempStr ToggleFormButtonResultTemp(int pageNo, int idx, int* exitCodeOut = nullptr);
TempStr SetFormChoiceResultTemp(int pageNo, int idx, Str value, int* exitCodeOut = nullptr);
void DiscardUnsavedChangesInAllTabs();
TempStr ResolveUnsavedChangesResultTemp(Str action, Str path, int* exitCodeOut = nullptr);
TempStr RefHoverResultTemp(Str action, int x, int y, int pageNo = 0, int* exitCodeOut = nullptr);
TempStr TemporaryFileResultTemp(Str action, int* exitCodeOut = nullptr);
TempStr PageInfoResultTemp(int* exitCodeOut = nullptr);
TempStr SidebarThumbnailsResultTemp(int* exitCodeOut = nullptr);
TempStr FrameNcStripsResultTemp(int* exitCodeOut = nullptr);
TempStr FrameTopEdgeResultTemp(Str action, int* exitCodeOut = nullptr);
TempStr WheelWhileClosingResultTemp(int* exitCodeOut = nullptr);
TempStr TouchSelResultTemp(Str action, Str word, int* exitCodeOut = nullptr);

// implemented by each app
Point CanvasToScreenPt(MainWindow* win, Point pt);

// helpers shared with each app's test commands
void ExtractPageTextToStdout(EngineBase* engine, int pageNo);
IPageDestination* NthDestInToc(TocItem* item, int target, int& counter);
TocItem* NthTocItemWithDest(TocItem* item, int target, int& counter);
bool FindWordCenter(EngineBase* engine, int pageNo, Str word, double* xOut, double* yOut);
int CountNonWhitePixels(Pixmap* bmp);
TempStr PixmapRgbHexTemp(Pixmap* px, int x, int y);
Pixmap* EnsureReadablePixmap(Pixmap* p);
Point FindEmptySpotOnPage(MainWindow* win, DisplayModel* dm, int pageNo);
