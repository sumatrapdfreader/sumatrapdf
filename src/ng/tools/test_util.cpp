/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/File.h"
#include "base/WinDynCalls.h"
#include "base/DbgHelpDyn.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

extern void ArchiveTest();
extern void ZipDirTest();
extern void ArchiveWarnTest();
extern void ArchiveTarLazyTest();
extern void ArchiveRarHugeEntryTest();
extern void ArchiveTarHugeEntryTest();
extern void BaseUtilTest();
extern void ByteOrderTests();
extern void CryptoUtilTest();
extern void CssParser_UnitTests();
extern void DictTest();
extern void DirRemoveAllTest();
extern void UncExistsTest();
extern void NonVirtualPathTest();
extern void FileWatcherOverflowTest();
extern void FileUtilTest();
extern void ExifTest();
extern void GuessFileTypeTest();
extern void JsonTest();
extern void SettingsUtilTest();
extern void SquareTreeTest();
extern void StrFormatTest();
extern void StrTest();
extern void StrVecTest();
extern void VecTest();
extern bool AnnotSearch_UnitTests();
extern void ChapterTable_UnitTests();
extern void MobiDoc_UnitTests();
extern void Ofd_UnitTests();
extern void LitDoc_UnitTests();
extern void RtfDoc_UnitTests();
extern void PdfSync_UnitTests();
extern void TextSelection_UnitTests();
extern void InkShapes_UnitTests();
extern void SmartMargins_UnitTests();
extern void PdfContentEdit_UnitTests();
extern void PagePosition_UnitTests();
extern void SumatraPDF_UnitTests();
extern void DocumentLayout_UnitTests();
extern void RenderScale_UnitTests();
extern void CommandAvailability_UnitTests();
extern void MergePdf_UnitTests();
extern void Annotation_UnitTests();
extern void EngineDjvuDec_UnitTests();
extern void TipMarkup_UnitTests();
extern void ContentHash_UnitTests();
extern void BerSize_UnitTests();
extern void ReadAloudHighlight_UnitTests();
extern void RefHoverTest();
extern void AppSettingsTest();
extern bool ShortcutParse_UnitTestShiftedPunct();
extern bool ShortcutParse_UnitTestGpuiStroke();
extern bool ShortcutParse_UnitTestAccelTable();
extern bool MarkdownModel_UnitTestBrowserNavigationUrl();
extern bool MarkdownToc_UnitTestHtmlLinks();
extern bool MarkdownToc_UnitTestHtmlHeadings();
extern bool MarkdownToc_UnitTestMermaid();
extern bool MarkdownToc_UnitTestMath();
extern bool MarkdownToc_UnitTestConcurrentParse();
extern bool MarkdownToc_UnitTestHighlightWikilinks();
extern bool MarkdownToc_UnitTestTextView();
extern bool ManualPages_UnitTest();
#if IS_DEBUG
extern bool PdfDarkModeImageStats_UnitTest();
extern bool EbookDoc_UnitTestLoading();
extern bool EbookDoc_UnitTestLinearNo();
extern bool EbookDoc_UnitTestUtf16BeTwice();
bool GumboHtmlParser_UnitTest();
bool DisplayMode_UnitTestZoom();
bool DocumentLayout_UnitTestColumns();
bool Translations_UnitTestUnescape();
bool Translations_UnitTestLocale();
bool Translations_UnitTestLookup();
bool Translations_UnitTestAccessKeys();
bool Eutl_UnitTestListedCache();
extern bool Accelerators_UnitTestFolderNavIsSafe();
extern bool NavFiles_UnitTestHidden();
#if !OS_WIN
extern bool MeasurementSystem_UnitTests();
extern bool DpiPosix_UnitTests();
#if !OS_WASM
extern bool AppToolsPosix_UnitTests();
extern bool Launch_UnitTests();
#endif
#endif
extern bool Accelerators_UnitTestTreeTakesLetters();
extern bool Accelerators_UnitTestCreateAnnotEdit();
extern bool Accelerators_UnitTestCustomShortcutShown();
#endif
#if OS_WIN
extern void ClipboardImageTest();
extern void WinUtilTest();
#endif
#if OS_POSIX
extern void FileWatcher_UnitTests();
#if !OS_WASM
extern bool PlatformFontPosix_UnitTests();
#endif
#endif

// ng: test data lives in docs/test/. Works when run from the repo root and
// from anywhere else: the exe is in out/<platform>/<cfg>/, so look up from it
TempStr TestDocPathTemp(Str relPath) {
    TempStr path = str::DupTemp(relPath);
    if (file::Exists(path)) {
        return path;
    }
    constexpr int kMaxLevelsUp = 5;
    TempStr dir = GetSelfExeDirTemp();
    for (int i = 0; i < kMaxLevelsUp && len(dir) > 0; i++) {
        TempStr candidate = path::JoinTemp(dir, relPath);
        if (file::Exists(candidate)) {
            return candidate;
        }
        dir = path::GetDirTemp(dir);
    }
    return path;
}

#if OS_WIN
static LONG WINAPI ForAiCrashHandler(EXCEPTION_POINTERS* exceptionInfo) {
    printf("test_util crash\n");
    str::Builder s;
    dbghelp::GetExceptionInfo(s, exceptionInfo);
    PrintStdout(ToStr(s));
    fflush(stdout);
    ExitProcess(7);
    return EXCEPTION_EXECUTE_HANDLER;
}

// -for-ai: print assertion and crash callstacks to stdout instead of breaking
// into a debugger, so a script can report the failure
static void SetupForAi() {
    if (!dbghelp::Initialize(ToWStrTemp(GetSelfExeDirTemp()), true)) {
        printf("failed to initialize dbghelp symbols\n");
    }
    SetUnhandledExceptionFilter(ForAiCrashHandler);
}
#endif

int main(int argc, char** argv) {
    bool forAi = false;
    for (int i = 1; i < argc; i++) {
        if (str::Eq(Str(argv[i]), StrL("-for-ai"))) {
            forAi = true;
        }
    }
    if (forAi) {
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        utassert_set_for_ai(true);
    }
    printf("Running unit tests\n");

    InitDynCalls();
#if OS_WIN
    if (forAi) {
        SetupForAi();
    }
#endif

    ArchiveTest();
    ZipDirTest();
    ArchiveWarnTest();
    ArchiveTarLazyTest();
    ArchiveRarHugeEntryTest();
    ArchiveTarHugeEntryTest();
    BaseUtilTest();
    ByteOrderTests();
    CryptoUtilTest();
    CssParser_UnitTests();
    DictTest();
    DirRemoveAllTest();
    UncExistsTest();
    NonVirtualPathTest();
    FileWatcherOverflowTest();
    FileUtilTest();
    ExifTest();
    GuessFileTypeTest();
    JsonTest();
    SettingsUtilTest();
    SquareTreeTest();
    StrFormatTest();
    StrTest();
    StrVecTest();
    VecTest();
    utassert(AnnotSearch_UnitTests());
    ChapterTable_UnitTests();
    MobiDoc_UnitTests();
    Ofd_UnitTests();
    LitDoc_UnitTests();
    RtfDoc_UnitTests();
    PdfSync_UnitTests();
    TextSelection_UnitTests();
    InkShapes_UnitTests();
    SmartMargins_UnitTests();
    PdfContentEdit_UnitTests();
    PagePosition_UnitTests();
    SumatraPDF_UnitTests();
    DocumentLayout_UnitTests();
    RenderScale_UnitTests();
    CommandAvailability_UnitTests();
    MergePdf_UnitTests();
    Annotation_UnitTests();
    EngineDjvuDec_UnitTests();
    TipMarkup_UnitTests();
    ContentHash_UnitTests();
    BerSize_UnitTests();
    ReadAloudHighlight_UnitTests();
    RefHoverTest();
    AppSettingsTest();
    utassert(ShortcutParse_UnitTestShiftedPunct());
    utassert(ShortcutParse_UnitTestGpuiStroke());
    utassert(ShortcutParse_UnitTestAccelTable());
    utassert(MarkdownModel_UnitTestBrowserNavigationUrl());
    utassert(MarkdownToc_UnitTestHtmlLinks());
    utassert(MarkdownToc_UnitTestHtmlHeadings());
    utassert(MarkdownToc_UnitTestMermaid());
    utassert(MarkdownToc_UnitTestMath());
    utassert(MarkdownToc_UnitTestConcurrentParse());
    utassert(MarkdownToc_UnitTestHighlightWikilinks());
    utassert(MarkdownToc_UnitTestTextView());
    utassert(ManualPages_UnitTest());
#if IS_DEBUG
    utassert(PdfDarkModeImageStats_UnitTest());
    utassert(Accelerators_UnitTestFolderNavIsSafe());
    utassert(EbookDoc_UnitTestLoading());
    utassert(EbookDoc_UnitTestLinearNo());
    utassert(EbookDoc_UnitTestUtf16BeTwice());
    utassert(GumboHtmlParser_UnitTest());
    utassert(DisplayMode_UnitTestZoom());
    utassert(DocumentLayout_UnitTestColumns());
    utassert(Translations_UnitTestUnescape());
    utassert(Translations_UnitTestLocale());
    utassert(Translations_UnitTestLookup());
    utassert(Translations_UnitTestAccessKeys());
    utassert(Eutl_UnitTestListedCache());
    utassert(NavFiles_UnitTestHidden());
#if !OS_WIN
    utassert(MeasurementSystem_UnitTests());
    utassert(DpiPosix_UnitTests());
#if !OS_WASM
    utassert(AppToolsPosix_UnitTests());
    utassert(Launch_UnitTests());
#endif
#endif
    utassert(Accelerators_UnitTestTreeTakesLetters());
    utassert(Accelerators_UnitTestCreateAnnotEdit());
    utassert(Accelerators_UnitTestCustomShortcutShown());
#endif
#if OS_WIN
    ClipboardImageTest();
    WinUtilTest();
#endif
#if OS_POSIX
    FileWatcher_UnitTests();
#if !OS_WASM
    utassert(PlatformFontPosix_UnitTests());
#endif
#endif

    int res = utassert_print_results();
    DestroyTempArena();
    return res;
}
