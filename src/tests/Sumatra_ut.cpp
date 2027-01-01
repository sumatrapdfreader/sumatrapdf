/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Http.h"

#if IS_DEBUG

#include <ktmw32.h>
#include <sddl.h>

#include "base/AutoWin.h"

#include "base/WinDynCalls.h"
#include "base/DbgHelpDyn.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/GuessFileType.h"
#include "base/SettingsUtil.h"
#include "base/Win.h"
#include "base/CrashHandler.h"
#include "base/Zip.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/TabColors.h"
#include "gui/VirtCtrl.h"

#include "AppTools.h"
#include "SumatraConfig.h"
#include "Version.h"
#include "Installer.h"
#include "Settings.h"
#include "DocController.h"
#include "DocProperties.h"
#include "PdfDate.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "AppSettings.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "WindowTab.h"
#include "Flags.h"
#include "Commands.h"
#include "Annotation.h"
#include "CommandAvailability.h"
#include "CommandPalette.h"
#include "CommandPaletteCommon.h"
#include "FilterHighlightDraw.h"
#include "NavFilesInFolder.h"
#include "Translations.h"
#include "SvgIcons.h"
#include "SignatureUICommon.h"
#include "StripGroups.h"
#include "AppUnitTests.h"
#include "Theme.h"
#include "PDFScript.h"
#include "RegistryPreview.h"
#include "RegistrySearchFilter.h"
#include "MainWindow.h"
#include "HomePage.h"
#include "HomePageCommon.h"
#include "UpdateCheck.h"
#include "UpdateCheckCommon.h"
#include "ExplorerQuickLook.h"
#include "shared/PdfToolsCommon.h"
#include "OleDragDropCommon.h"
#include "Ocr.h"
#include "SumatraLog.h"
#include "AnnotFilterToolbarCommon.h"

// must be last to over-write assert()
#include "base/tests/UtAssert.h"

// in src/shared/tests/SumatraCommon_ut.cpp
void BenchRangeTest();
TempStr DocURIToLocalManualUrlTemp(Str docURI);
void versioncheck_test();
void hexstrTest();
void colorTest();
void PngSizeTest();
void parseCommandsTest();
void DocPropertiesTest();
void JsMenuTest();
void HtmlImageCacheTest();
void HtmlFormatterNarrowPageTest();
void PrintAdvancedDefaultsTest();
void ParseFileArgsTest();
void ParseCommandLineTest();
void RestrictedUseConfigTest();
void CustomAIContextSettingsTest();
void CrashReportSettingsTest();
void ControlFrameActionTest();
void HexViewTest();
void SumatraPDFWebTest();
void HttpTransferTest();
void OpenDdeCmdTest();
void UpdateCheckDecisionTest();
bool TouchpadGesture_UnitTest();

// in src/base/tests/
void ArchiveTest();
void ZipDirTest();
void ArchiveWarnTest();
void ArchiveTarLazyTest();
void ArchiveRarHugeEntryTest();
void ArchiveTarHugeEntryTest();
void BaseUtilTest();
void ByteOrderTests();
void ClipboardImageTest();
void CryptoUtilTest();
void CssParser_UnitTests();
void DictTest();
void DirRemoveAllTest();
void UncExistsTest();
void NonVirtualPathTest();
void FileWatcherOverflowTest();
void FileUtilTest();
void UpdateTempFileTests();
void ExifTest();
void GuessFileTypeTest();
void JsonTest();
void RefHoverTest();
void SettingsUtilTest();
void SquareTreeTest();
void StrFormatTest();
void StrTest();
void StrVecTest();
void VecTest();
void WinUtilTest();

// in src/tests/*_ut.cpp
void ChapterTable_UnitTests();
void LitDoc_UnitTests();
void RtfDoc_UnitTests();
void MobiDoc_UnitTests();
void Ofd_UnitTests();
void PagePosition_UnitTests();
void PdfSync_UnitTests();
void CachedObjects_UnitTests();
bool PdfDarkModeImageStats_UnitTest();

void CommandPaletteModel_UnitTests();
void TextSelection_UnitTests();
void InkShapes_UnitTests();
void SmartMargins_UnitTests();
void PdfContentEdit_UnitTests();
void EngineDjvuDec_UnitTests();
void Layout_UnitTests();
void VirtCtrl_UnitTests();
bool PlatformTextCache_UnitTest();
bool TableOfContents_UnitTestSnapshotNamedDest();
bool TableOfContents_UnitTestFavoriteTooltip();
bool Translations_UnitTestUnescape();
bool Translations_UnitTestLocale();
bool Translations_UnitTestLookup();
bool Translations_UnitTestAccessKeys();
bool Eutl_UnitTestListedCache();
bool MarkdownModel_UnitTestBrowserNavigationUrl();
bool MarkdownToc_UnitTestHtmlLinks();
bool MarkdownToc_UnitTestHtmlHeadings();
bool MarkdownToc_UnitTestMermaid();
bool MarkdownToc_UnitTestMath();
bool MarkdownToc_UnitTestConcurrentParse();
bool PdfSync_UnitTestNumberLocale();
bool AppTools_UnitTestCaptionVisible();
bool RenderCache_UnitTestStandIn();
bool MarkdownToc_UnitTestHighlightWikilinks();
bool MarkdownToc_TestLineBreaks();
bool EbookDoc_UnitTestNormalizeURL();
bool EbookDoc_UnitTestTocFallback();
bool EbookDoc_UnitTestLoading();
bool EbookDoc_UnitTestLinearNo();
bool EbookDoc_UnitTestUtf16BeTwice();
bool GumboHtmlParser_UnitTest();
bool DisplayMode_UnitTestZoom();
bool DocumentLayout_UnitTestColumns();
bool ExternalViewers_UnitTestPDFXChangePaths();
bool ExternalViewers_UnitTestExtInList();
bool Canvas_UnitTestScrollLineAmount();
bool Canvas_UnitTestMiddleClickScrollSpeed();
void SmoothScrollMotion(double& pos, double& velocity, double target, double dtMs);
bool EngineMupdf_UnitTestEbookLineSpacingCss();
bool EngineMupdf_UnitTestFormatUnixTime();
bool EngineMupdf_UnitTestEbookFontFamilyCss();
bool EngineMupdf_UnitTestEbookMarginCss();
bool EngineMupdf_UnitTestMergeEBookUI();
bool EngineMupdf_UnitTestHtmlDrawAbort();
bool EngineMupdf_UnitTestPageLabels();
bool EngineBase_UnitTestTextOutlivesInvalidate();
bool EngineMupdf_UnitTestDoi();
bool Accelerators_UnitTestFolderNavIsSafe();
bool Accelerators_UnitTestTreeTakesLetters();
bool Accelerators_UnitTestCreateAnnotEdit();
bool Accelerators_UnitTestCustomShortcutShown();
bool AnnotSearch_UnitTests();
void ReadAloudHighlight_UnitTests();
bool RenderCache_UnitTestCookieUnlocked();
bool RenderCache_UnitTestPredictiveRows();
bool RenderCache_UnitTestBitmapBudget();
bool RenderCache_UnitTestFullOfOneVisiblePage();
bool RenderCache_UnitTestFullOfOldZoom();
bool RenderCache_UnitTestReduceTileSize();
bool DisplayModel_UnitTestZoomFallback();
bool EngineEbook_UnitTestUrlLink();
bool DisplayModel_UnitTestFreePanFirstPage();
bool DocController_UnitTestDestroyHook();
bool AdvancedSettings_UnitTestPolicyEdits();
bool Commands_UnitTestIdLimit();
bool PathFromFileUriTemp(Str uri, TempStr* pathOut, Str* fragmentOut);

// promos from the update check arrive after the home page parsed its tips
static void ServerPromoTest() {
    EnsureTipsParsed();
    int n = len(gPromoLines);
    Str d = StrL(
        "[SumatraPDF]\nLatest: 3.6\n[Promo]\n"
        "[\n  Name = Foo\n  URL = https://foo.example\n  Info = Bar\n]\n"
        "[\n  Name = Edna\n  URL = https://edna.arslexis.io\n  Info = Notes\n]\n");
    delete ParseUpdateInfo(d);
    utassert(len(gPromoLines) == n + 1 && str::Eq(gPromoLines[n], StrL("Try [Foo](https://foo.example): Bar")));
    FreeHomePageTips();
}

// a command link's tooltip is what the command does, not its name
static void LinkTooltipTest() {
    utassert(str::Eq(LinkTooltipTemp(StrL("CmdInstallPrereleaseUpdate")), StrL("Install Pre-Release Update")));
    // arguments after the command name
    Str desc = GetCommandDescription(CmdFixDefaultApp);
    utassert(len(desc) > 0 && str::Eq(LinkTooltipTemp(StrL("CmdFixDefaultApp .pdf")), desc));
    // a url shows itself, an unknown command nothing
    utassert(str::Eq(LinkTooltipTemp(StrL("https://example.com")), StrL("https://example.com")));
    utassert(len(LinkTooltipTemp(StrL("CmdNoSuchCommand"))) == 0);
}

// help links open the right manual page: the Annotations window's "Search
// syntax" button opened Editin.html, StrL() of a pointer (#6682)
static void DocURITest() {
    TempStr url = DocURIToLocalManualUrlTemp(StrL(kAnnotSearchSyntaxDocUri));
    utassert(str::EndsWith(url, StrL("/Editing-annotations.html#search-syntax")));
    url = DocURIToLocalManualUrlTemp(StrL("/Run-PDF-script"));
    utassert(str::EndsWith(url, StrL("/Run-PDF-script.html")));
}

static void FileUriTest() {
    struct {
        Str uri;
        Str path;
    } cases[] = {
        {StrL("file:///C:/a%20b/x.pdf"), StrL("C:\\a b\\x.pdf")},
        {StrL("file://server/share/x.pdf"), StrL("\\\\server\\share\\x.pdf")},
        {StrL("file://localhost/C:/x.pdf"), StrL("C:\\x.pdf")},
        {StrL("file:C:/x.pdf"), StrL("C:\\x.pdf")},
    };
    for (auto& c : cases) {
        TempStr path;
        utassert(PathFromFileUriTemp(c.uri, &path, nullptr));
        utassert(str::Eq(path, c.path));
    }
    TempStr path;
    Str frag;
    utassert(PathFromFileUriTemp(StrL("file:///C:/x.pdf#page=2"), &path, &frag));
    utassert(str::Eq(path, StrL("C:\\x.pdf")) && str::Eq(frag, StrL("page=2")));
    utassert(!PathFromFileUriTemp(StrL("https://x.com/a.pdf"), &path, nullptr));
}

// every SidebarView the app saves must survive loading; the settings enum used
// to drop signatures / layers, which came back as bookmarks
static void SidebarViewSettingTest() {
    for (int i = 0; i < kSidebarViewCount; i++) {
        SidebarView v = (SidebarView)i;
        TempStr data =
            fmt("FileStates [\n\t[\n\t\tFilePath = C:\\a.pdf\n\t\tSidebarView = %s\n\t]\n]\n", SidebarViewToStr(v));
        Settings* settings = NewSettings(data);
        utassert(settings && settings->fileStates && len(*settings->fileStates) == 1);
        Str got = (*settings->fileStates)[0]->sidebarView;
        utassert(SidebarViewFromStr(got, SidebarView::Bookmarks) == v);
        DeleteSettings(settings);
    }
}

// Chinese instructions can have no spaces, but the key still needs its own keycap.
static void PaletteHintTest() {
    Str lang = trans::GetCurrentLangCode();
    trans::SetCurrentLangByCode(StrL("cn"));
    defer {
        trans::SetCurrentLangByCode(lang);
    };
    PaletteHint hints[kPaletteMaxHints];
    PaletteHelpHints(kHelpSettings, hints);
    utassert(str::Eq(hints[0].key, Tr("Enter")));
    utassert(str::Eq(hints[0].desc, Tr("Change")));
    utassert(str::Eq(hints[1].desc, Tr("Reset to Default")));
    PaletteHelpHints(kHelpSettingValue, hints);
    utassert(str::Eq(hints[0].key, Tr("Enter")));
    utassert(str::Eq(hints[0].desc, Tr("Apply")));
    PaletteHelpHints(kHelpSmartTab, hints);
    utassert(str::Eq(hints[2].key, StrL("Space")));
    utassert(len(hints[2].desc) > 0);
}

// a color setting's row gets a swatch of its value, or of the value being typed
static void TabHoverColorTest() {
    for (Color inactive : {MkRgb(230, 230, 230), MkRgb(50, 50, 50)}) {
        for (Color custom : {kColorUnset, MkRgb(255, 215, 120), MkRgb(0, 0, 255), MkRgb(130, 130, 130)}) {
            auto bg = [&](bool selected, bool hovered) {
                return TabBackgroundColor(kColWhite, inactive, custom, selected, hovered, false);
            };
            utassert(bg(true, true) == bg(true, false));
            utassert(bg(false, false) == (custom == kColorUnset ? inactive : AccentColor(custom, 25)));
            utassert(ContrastRatio(bg(false, false), bg(false, true)) >= 1.3f);
        }
    }
}

static void PaletteRowColorTest() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }

    StrVecCP rows;
    CollectSettingRows(rows);
    // an unset (empty) color has no swatch
    int nSwatches = 0;
    Color col;
    for (int i = 0; i < len(rows); i++) {
        ItemDataCP* d = rows.AtData(i);
        if (!PaletteRowColor(d, rows[i], &col)) {
            continue;
        }
        utassert(d->settingType == SettingType::Color);
        nSwatches++;
    }
    utassert(nSwatches > 0);

    ItemDataCP typed;
    typed.settingType = SettingType::Color;
    typed.settingPath = StrL("FixedPageUI.TextColor");
    utassert(PaletteRowColor(&typed, StrL("#ff0000"), &col));
    utassert(col == kColRed);
    utassert(!PaletteRowColor(&typed, StrL("not a color"), &col));

    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
}

// a disabled ghost button (Merge PDF's Remove) must look different from an
// enabled one in every built-in theme (#6478)
static void GhostButtonDisabledTest() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    CreateThemeCommands();

    int nBuiltIn = ThemeGetCount() - len(*gSettings->themes);
    for (int i = 0; i < nBuiltIn; i++) {
        SetThemeByIndex(i);
        VirtButton b(StrL("Remove"), nullptr);
        SetVirtButtonStyle(&b, VirtButtonStyle::Ghost);
        Color bg = b.GetColor(kColBtnBg);
        Color enabled = b.TextColor(bg);
        b.SetFlag(vwfEnabled, false);
        Color disabled = b.TextColor(bg);
        float delta = GetLightness(enabled) - GetLightness(disabled);
        utassert(delta > 20 || delta < -20);

        // secondary text (dialog labels, hints) and disabled text stay readable;
        // neither has to beat the theme's own text
        Color ctlBg = ThemeWindowControlBackgroundColor();
        float textRatio = ContrastRatio(ThemeWindowTextColor(), ctlBg);
        utassert(ContrastRatio(ThemeWindowDarkerTextColor(), ctlBg) >= std::min(4.5f, textRatio) - 0.05f);
        utassert(ContrastRatio(ThemeWindowTextDisabledColor(), ctlBg) >= std::min(3.f, textRatio) - 0.05f);
    }
    utassert(ContrastRatio(kColBlack, kColWhite) > 20.9f);

    SetThemeByIndex(0);
    if (!prevSettings) {
        FreeThemes();
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
}

// RapidOCR and PaddleOCR are detected from site-packages on disk; starting
// Python at startup got the app killed by endpoint protection (#6680).
static void ExternalOcrDetectionTest() {
    TempStr root = GetTempFilePathTemp(StrL("ocr"));
    file::Delete(root);
    utassert(dir::Create(root));
    defer {
        dir::RemoveAll(root);
    };
    // rel uses '/', which SHCreateDirectoryExW rejects
    auto at = [&](Str rel) {
        StrVec parts;
        Split(&parts, rel, StrL("/"), true);
        TempStr d = root;
        for (Str part : parts) {
            d = path::JoinTemp(d, part);
        }
        return d;
    };
    auto mkdir = [&](Str rel) {
        TempStr d = at(rel);
        utassert(dir::CreateAll(d));
        return d;
    };
    auto write = [&](Str dir, Str name, Str data) { utassert(file::WriteFile(path::JoinTemp(dir, name), data)); };
    // python.exe is never run, so it doesn't need to be a program
    auto python = [&](Str rel, Str dll) {
        TempStr d = mkdir(rel);
        write(d, StrL("python.exe"), StrL("not a program"));
        if (len(dll)) {
            write(d, dll, StrL("dll"));
        }
        return d;
    };
    auto site = [&](Str rel, std::initializer_list<Str> dirs) {
        TempStr sp = mkdir(rel);
        for (Str d : dirs) {
            utassert(dir::CreateAll(path::JoinTemp(sp, d)));
        }
    };

    // RapidOCR 3 with its runtime
    TempStr sys = python(StrL("sys"), StrL("python313.dll"));
    site(StrL("sys/Lib/site-packages"), {StrL("rapidocr"), StrL("rapidocr-3.4.0.dist-info"), StrL("onnxruntime")});
    // PaddleOCR 2 is not the API we call
    TempStr old = python(StrL("old"), StrL("python312.dll"));
    site(StrL("old/Lib/site-packages"), {StrL("paddleocr"), StrL("paddleocr-2.9.1.dist-info"), StrL("paddle")});
    // venv with PaddleOCR, its runtime only in the base install it includes
    python(StrL("base"), StrL("python313.dll"));
    site(StrL("base/Lib/site-packages"), {StrL("paddle")});
    TempStr venv = python(StrL("venv/Scripts"), {});
    site(StrL("venv/Lib/site-packages"), {StrL("paddleocr"), StrL("paddleocr-3.0.0.dist-info")});
    TempStr base = at(StrL("base"));
    write(at(StrL("venv")), StrL("pyvenv.cfg"),
          fmt("home = %s\r\ninclude-system-site-packages = true\r\nversion = 3.13.0\r\n", base));
    // the same venv without system site-packages has no runtime
    TempStr isolated = python(StrL("isolated/Scripts"), {});
    site(StrL("isolated/Lib/site-packages"), {StrL("paddleocr"), StrL("paddleocr-3.0.0.dist-info")});
    write(at(StrL("isolated")), StrL("pyvenv.cfg"),
          fmt("home = %s\ninclude-system-site-packages = false\nversion = 3.13.0\n", base));
    // runtime in the user's site-packages (%APPDATA%\Python\Python313)
    TempStr usr = python(StrL("usr"), StrL("python313.dll"));
    site(StrL("usr/Lib/site-packages"), {StrL("rapidocr"), StrL("rapidocr-3.1.0.dist-info")});
    TempStr appData = at(StrL("appdata"));
    site(StrL("appdata/Python/Python313/site-packages"), {StrL("onnxruntime")});
    TempStr noAppData = at(StrL("none"));

    auto exe = [](Str dir) { return path::JoinTemp(dir, StrL("python.exe")); };
    auto check = [&](std::initializer_list<Str> dirs, Str userDir, Str rapid, Str paddle) {
        StrVec pathDirs;
        for (Str d : dirs) {
            pathDirs.Append(d);
        }
        StrVec found;
        FindExternalOcrPythons(JoinTemp(&pathDirs, StrL(";")), userDir, found);
        utassert(len(found) == 2);
        utassert(str::EqI(found[0], len(rapid) ? exe(rapid) : Str{}));
        utassert(str::EqI(found[1], len(paddle) ? exe(paddle) : Str{}));
    };
    check({old, sys}, noAppData, sys, {});
    check({old, venv}, noAppData, {}, venv);
    check({isolated}, noAppData, {}, {});
    check({isolated, venv, sys}, noAppData, sys, venv);
    check({usr}, appData, usr, {});
    check({usr}, noAppData, {}, {});
}

// Shift+I on the Light theme turns pages black; its dark blue link color
// doesn't read there, so links are inverted like other ink: blue to yellow,
// not left dark blue (#6679). A link color that is used must read on the page.
static void PageLinkColorTest() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    CreateThemeCommands();
    bool prevInvert = GetInvertPageColors();
    SetInvertPageColors(true);

    SetThemeByIndex(0); // Light
    Color bg;
    Color text = ThemePageRenderColors(bg);
    utassert(!IsLightColor(bg));
    Color link = ThemePageLinkColor(bg);
    utassert(link == 0);

    // the issue's link ink, rgb(26, 51, 179), recolored for those pages
    Pixmap* px = AllocPixmap(1, 1, PixmapFormat::BGR8);
    utassert(px && px->data);
    px->data[0] = 179;
    px->data[1] = 51;
    px->data[2] = 26;
    RecolorPixmap(px, text, bg, link);
    // yellow: red and green high, blue low
    utassert(px->data[2] > 180 && px->data[1] > 160 && px->data[0] < 110);
    FreePixmap(px);

    int nBuiltIn = ThemeGetCount() - len(*gSettings->themes);
    for (int i = 0; i < nBuiltIn; i++) {
        SetThemeByIndex(i);
        ThemePageRenderColors(bg);
        link = ThemePageLinkColor(bg);
        utassert(link == 0 || ContrastRatio(link, bg) >= 3.f);
    }
    SetThemeByIndex(1); // Dark: its gray link reads on black pages
    ThemePageRenderColors(bg);
    utassert(ThemePageLinkColor(bg) != 0);

    SetInvertPageColors(prevInvert);
    SetThemeByIndex(0);
    if (!prevSettings) {
        FreeThemes();
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
}

static void ExpandPDFScriptTest() {
    StrVec none;
    utassert(str::Eq(ExpandPDFScript(StrL("print(1);\n"), none), StrL("print(1);\n")));

    StrVec inputOnly;
    inputOnly.Append(StrL("C:\\docs\\a \"b\".pdf"));
    utassert(str::Eq(ExpandPDFScript(StrL("print(1);\n"), inputOnly), StrL("print(1);\n")));
    utassert(str::Eq(ExpandPDFScript(StrL("\"<INPUT>\" \"<OUTPUT>\""), inputOnly),
                     StrL("\"C:\\\\docs\\\\a \\\"b\\\".pdf\" \"\"")));

    StrVec emptyOut;
    emptyOut.Append(StrL("in.pdf"));
    emptyOut.Append(Str());
    utassert(str::Eq(ExpandPDFScript(StrL("print(\"ok\");\n"), emptyOut), StrL("print(\"ok\");\n")));

    StrVec both;
    both.Append(StrL("in.pdf"));
    both.Append(StrL("out.pdf"));
    utassert(str::Eq(ExpandPDFScript(StrL("\"<INPUT>\" \"<OUTPUT>\""), both), StrL("\"in.pdf\" \"out.pdf\"")));
}

static void PDFScriptArgHintTest() {
    Str script = StrL(
        "// Arg: <DIR>/<BASE>-[page].png : Output filename template (folder must exist)\n"
        "// Arg: <DIR>/<BASE>-[page].png : Image filename template (.png or .jpg; folder must exist)\n"
        "// Arg: Page %page / %lastpage : Footer text (empty = none)\n"
        "// Arg: x : Keep (this) word\n");
    StrVec values;
    StrVec hints;
    GetPDFScriptArgs(script, StrL("C:\\docs\\a.pdf"), values, hints);
    utassert(len(hints) == 4);
    utassert(str::Eq(hints[0], StrL("Output filename template")));
    utassert(str::Eq(hints[1], StrL("Image filename template")));
    utassert(str::Eq(hints[2], StrL("Footer text")));
    utassert(str::Eq(hints[3], StrL("Keep (this) word")));
    utassert(str::EndsWith(values[0], StrL("a-[page].png")));
}

#define kUtThumbnailIid "{e357fccd-a995-4576-b01f-234630154e96}"
#define kUtPreviewIid "{8895b1c6-b41f-4c1c-a562-0d564250836f}"
#define kUtForeignClsid "{11111111-2222-3333-4444-555555555555}"
#define kUtStaleClsid "{66666666-7777-8888-9999-000000000000}"

static TempStr UtShellExTemp(Str ext, Str iid) {
    return ReadRegStrTemp(HKEY_CURRENT_USER, fmt("Software\\Classes\\%s\\shellex\\%s", ext, iid), {});
}

// PdfPreview.dll (un)registration leaves other apps' handlers alone (#6442).
// HKCR, HKCU and HKLM are redirected to scratch keys; HKCR doesn't merge the
// HKCU one, so a handler Explorer would see is written to both.
static void PreviewHandlersTest() {
    Str root = StrL("Software\\SumatraPDF-unit-tests\\preview-handlers");
    DeleteRegKey(HKEY_CURRENT_USER, root);
    HKEY predefs[3] = {HKEY_CLASSES_ROOT, HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    Str names[3] = {StrL("cr"), StrL("cu"), StrL("lm")};
    HKEY keys[3]{};
    for (int i = 0; i < 3; i++) {
        WCHAR* path = CWStrTemp(fmt("%s\\%s", root, names[i]));
        LSTATUS st =
            RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &keys[i], nullptr);
        utassert(st == ERROR_SUCCESS);
    }
    bool overridden = true;
    for (int i = 0; i < 3; i++) {
        overridden &= RegOverridePredefKey(predefs[i], keys[i]) == ERROR_SUCCESS;
    }
    utassert(overridden);
    if (!overridden) {
        goto Exit;
    }

    {
        // another app's thumbnailer for .epub, a stale one for .mobi
        Str epubThumb = StrL(".epub\\shellex\\" kUtThumbnailIid);
        WriteRegStr(HKEY_CLASSES_ROOT, epubThumb, {}, StrL(kUtForeignClsid));
        CreateRegKey(HKEY_CLASSES_ROOT, StrL("CLSID\\" kUtForeignClsid "\\InProcServer32"));
        WriteRegStr(HKEY_CURRENT_USER, fmt("Software\\Classes\\%s", epubThumb), {}, StrL(kUtForeignClsid));
        WriteRegStr(HKEY_CLASSES_ROOT, StrL(".mobi\\shellex\\" kUtThumbnailIid), {}, StrL(kUtStaleClsid));

        PreviewHandlers foreign = GetForeignPreviewHandlers();
        utassert(foreign.preview == 0);
        utassert(foreign.thumbnails != 0 && (foreign.thumbnails & (foreign.thumbnails - 1)) == 0);

        PreviewHandlers which{kAllPreviewExts, kAllPreviewExts & ~foreign.thumbnails};
        utassert(InstallPreviewDll(StrL("C:\\SumatraPDF\\PdfPreview.dll"), false, which));
        utassert(str::Eq(UtShellExTemp(StrL(".epub"), StrL(kUtThumbnailIid)), StrL(kUtForeignClsid)));
        utassert(str::Eq(UtShellExTemp(StrL(".epub"), StrL(kUtPreviewIid)), StrL(kEpubPreviewClsid)));
        utassert(str::Eq(UtShellExTemp(StrL(".pdf"), StrL(kUtThumbnailIid)), StrL(kPdfPreviewClsid)));
        utassert(str::Eq(UtShellExTemp(StrL(".mobi"), StrL(kUtThumbnailIid)), StrL(kMobiPreviewClsid)));

        // preview pane only
        UninstallPreviewDll();
        utassert(InstallPreviewDll(StrL("C:\\SumatraPDF\\PdfPreview.dll"), false, {kAllPreviewExts, 0}));
        utassert(len(UtShellExTemp(StrL(".pdf"), StrL(kUtThumbnailIid))) == 0);
        utassert(str::Eq(UtShellExTemp(StrL(".pdf"), StrL(kUtPreviewIid)), StrL(kPdfPreviewClsid)));

        UninstallPreviewDll();
        utassert(str::Eq(UtShellExTemp(StrL(".epub"), StrL(kUtThumbnailIid)), StrL(kUtForeignClsid)));
        utassert(len(UtShellExTemp(StrL(".pdf"), StrL(kUtPreviewIid))) == 0);
        utassert(len(UtShellExTemp(StrL(".epub"), StrL(kUtPreviewIid))) == 0);
    }

Exit:
    for (int i = 0; i < 3; i++) {
        RegOverridePredefKey(predefs[i], nullptr);
        RegCloseKey(keys[i]);
    }
    DeleteRegKey(HKEY_CURRENT_USER, StrL("Software\\SumatraPDF-unit-tests"));
}

static void OnlineURLAllowedTest() {
    utassert(OnlineURLAllowed(StrL("https://web.sumatrapdfreader.org/api/files")));
    utassert(OnlineURLAllowed(StrL("http://localhost:9332/desktop-link")));
    utassert(OnlineURLAllowed(StrL("http://127.0.0.1:9332/api/files")));
    utassert(OnlineURLAllowed(StrL("https://web.sumatrapdfreader.org")));
    utassert(OnlineURLAllowed(StrL("http://localhost:9332")));
    utassert(OnlineURLAllowed(StrL("http://127.0.0.1:9332")));
    utassert(OnlineURLAllowed(StrL("https://web.sumatrapdfreader.org:443/api/files")));
    utassert(!OnlineURLAllowed(StrL("https://web.sumatrapdfreader.org.evil.example/api/files")));
    utassert(!OnlineURLAllowed(StrL("http://localhost")));
    utassert(!OnlineURLAllowed(StrL("http://localhost:80")));
    utassert(!OnlineURLAllowed(StrL("https://user@web.sumatrapdfreader.org/api/files")));
}

static bool OrderIs(const Vec<int>& order, std::initializer_list<int> want) {
    if (len(order) != (int)want.size()) {
        return false;
    }
    int i = 0;
    for (int v : want) {
        if (order[i++] != v) {
            return false;
        }
    }
    return true;
}

// a group's tabs gather where its first tab is
static void StripGroupOrderTest() {
    Vec<int> ids;
    Vec<int> order;
    utassert(!StripGroupOrder(ids, order));
    utassert(len(order) == 0);

    for (int id : {0, 1, 1, 0, 2, 2}) {
        VecAppend(ids, id);
    }
    utassert(!StripGroupOrder(ids, order));
    utassert(OrderIs(order, {0, 1, 2, 3, 4, 5}));

    // ids [0 A 0 A B]
    VecReset(ids);
    for (int id : {0, 7, 0, 7, 9}) {
        VecAppend(ids, id);
    }
    utassert(StripGroupOrder(ids, order));
    utassert(OrderIs(order, {0, 1, 3, 2, 4}));

    // ids [A B A B]
    VecReset(ids);
    for (int id : {3, 4, 3, 4}) {
        VecAppend(ids, id);
    }
    utassert(StripGroupOrder(ids, order));
    utassert(OrderIs(order, {0, 2, 1, 3}));
}

// a leading emoji or symbol + space is the group's icon
static void StripGroupIconTest() {
    struct {
        const char* name;
        const char* icon;
    } cases[] = {
        {"\xF0\x9F\x93\x9A Books", "\xF0\x9F\x93\x9A"},               // 📚
        {"\xE2\x98\x85 Todo", "\xE2\x98\x85"},                        // ★
        {"\xE2\x9D\xA4\xEF\xB8\x8F Fav", "\xE2\x9D\xA4\xEF\xB8\x8F"}, // ❤️ (with variation selector)
        // 👩‍💻: woman, zero width joiner, laptop
        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB Code", "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB"},
        {"\xF0\x9F\x87\xB5\xF0\x9F\x87\xB1 Poland", "\xF0\x9F\x87\xB5\xF0\x9F\x87\xB1"}, // 🇵🇱
        {"# Notes", "#"},
        {"Books", ""},
        {"A Tale", ""},
        {"2026 Taxes", ""},
        {"\xF0\x9F\x93\x9A", ""},                       // the icon alone is the name
        {"\xF0\x9F\x93\x9A ", ""},                      // nothing after the space
        {"\xF0\x9F\x93\x9A\xF0\x9F\x93\x9A Books", ""}, // two icons
        {"", ""},
    };
    for (auto& c : cases) {
        Str icon = StripGroupIcon(Str(c.name));
        utassert(str::Eq(icon, Str(c.icon)));
    }
}

// a CJK UI language on a Windows whose UI font is Segoe UI gets that script's UI font
static void GuiFontLangTest() {
    NONCLIENTMETRICS ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    if (!str::EqI(ToUtf8Temp(WStr(ncm.lfMessageFont.lfFaceName)), StrL("Segoe UI"))) {
        return;
    }
    struct {
        Str lang;
        Str face;
    } cases[] = {
        {StrL("cn"), StrL("Microsoft YaHei UI")}, {StrL("tw"), StrL("Microsoft JhengHei UI")},
        {StrL("ja"), StrL("Yu Gothic UI")},       {StrL("kr"), StrL("Malgun Gothic")},
        {StrL("en"), StrL("Segoe UI")},
    };
    for (auto& c : cases) {
        SetGuiFontLang(c.lang);
        PlatformFont* font = GetUserGuiFont(StrL("auto"), 17);
        LOGFONTW lf{};
        GetObjectW(font->GetHFont(), sizeof(lf), &lf);
        utassert(str::EqI(ToUtf8Temp(WStr(lf.lfFaceName)), c.face));
    }
    SetGuiFontLang({});
}

// a child that keeps its output open must not hold the reader past the timeout
static void AIChatReadUntilExitTest() {
    AIChatProcessLaunchResult launch;
    utassert(AIChatLaunchProcessWithStdoutPipe(StrL("cmd /c echo done"), {}, &launch));
    str::Builder out;
    utassert(AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 10 * 1000, out));
    AIChatCloseProcess(&launch.hProcess, true);
    utassert(str::Contains(ToStr(out), StrL("done")));

    utassert(AIChatLaunchProcessWithStdoutPipe(StrL("cmd /c \"echo hi & ping -n 30 127.0.0.1\""), {}, &launch));
    str::Builder out2;
    u64 start = GetTickCount64();
    bool exited = AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 1000, out2);
    u64 elapsed = GetTickCount64() - start;
    AIChatCloseProcess(&launch.hProcess, true);
    utassert(!exited);
    utassert(elapsed < 10 * 1000);
    utassert(str::Contains(ToStr(out2), StrL("hi")));
}

// CLI output parsing and process setup borrowed from Sumatra File Manager's AI chat
static void AIChatPermissionsTest() {
    Settings* defaults = NewSettings({});
    utassert(!defaults->antiGravity.autoApprove);
    utassert(!defaults->grokBuild.alwaysApprove);
    utassert(!defaults->codexBuild.skipSandbox);
    DeleteSettings(defaults);

    AIChatCmdArgs args{};
    args.exePath = StrL("provider.exe");
    args.model = StrL("model");
    args.dir = StrL("C:\\docs");
    args.filePath = StrL("C:\\docs\\a file.pdf");
    args.escapedInput = StrL("Summarize this document");
    for (bool isNew : {true, false}) {
        args.isNewSession = isNew;
        args.sessionId = isNew ? Str{} : StrL("12345678-1234-4234-8234-123456789abc");
        for (bool bypass : {false, true}) {
            args.flag = bypass;
            args.option = 1;
            TempStr agy = GetAntiGravityProvider()->BuildCmdLineTemp(args);
            utassert(str::Contains(agy, StrL(" --dangerously-skip-permissions ")) == bypass);
            utassert(str::Contains(agy, StrL(" --conversation ")) == !isNew);
            TempStr grok = GetGrokBuildProvider()->BuildCmdLineTemp(args);
            utassert(str::Contains(grok, StrL(" --always-approve ")) == bypass);
            utassert(str::Contains(grok, StrL(" -r ")) == !isNew);

            Str modes[] = {StrL("read-only"), StrL("workspace-write"), StrL("danger-full-access")};
            for (int i = 0; i < dimofi(modes); i++) {
                args.option = i;
                TempStr cmd = GetCodexBuildProvider()->BuildCmdLineTemp(args);
                Str next = isNew ? StrL(" --json ") : StrL(" resume --json ");
                utassert(str::Contains(cmd, fmt(" exec -s %s%s", modes[i], next)) == !bypass);
                utassert(str::Contains(cmd, StrL(" --dangerously-bypass-approvals-and-sandbox ")) == bypass);
                utassert(str::Contains(cmd, StrL(" -s ")) == !bypass);
                utassert(str::Contains(cmd, StrL(" resume ")) == !isNew);
            }
        }
    }
}

static void AIChatLocalPathTest() {
    auto check = [](Str href, Str expected) { utassert(str::Eq(AIChatLocalPathTemp(href), expected)); };
    check(StrL("file:///C:/My%20Notes/results.PDF#page=2"), StrL("C:\\My Notes\\results.PDF"));
    check(StrL("file://localhost/D:/out.png"), StrL("D:\\out.png"));
    check(StrL("/C:/work/out.md"), StrL("C:\\work\\out.md"));
    check(StrL("C:%5Cwork%5Cout.txt"), StrL("C:\\work\\out.txt"));
    check(StrL("results/plot%231.png"), StrL("results\\plot#1.png"));
    check(StrL("data.csv"), StrL("data.csv"));
    for (Str href : {StrL("https://example.com/doc.pdf"), StrL("file://server/share/doc.pdf"),
                     StrL("//server/share/doc.pdf"), StrL("%5c%5cserver%5cdoc.pdf"), StrL("file:////server/doc.pdf"),
                     StrL("file:///C:/run.cmd"), StrL("out.pdf.lnk"), StrL("x.exe%00.pdf"), StrL("C:out.pdf"),
                     StrL("javascript:out.pdf"), StrL("run.bat:note.txt"), StrL("run.exe?x.pdf"), StrL("#anchor")}) {
        utassert(!len(AIChatLocalPathTemp(href)));
    }
}

static void AIChatProviderTest() {
    // Go's encoder escapes <, > and &; a surrogate pair is one code point
    TempStr v = AIChatJsonStrTemp(StrL(R"({"c":"\u003cb\u003e x\u00e9 \ud83d\ude00 \/ \"q\""})"), StrL("c"));
    utassert(str::Eq(v, StrL("<b> x\xc3\xa9 \xf0\x9f\x98\x80 / \"q\"")));

    // Both Claude chat paths must ignore project settings, even when the
    // prompt looks like a CLI option or the user skips tool permissions.
    AIChatCmdArgs args{};
    args.exePath = StrL("claude.exe");
    args.model = StrL("sonnet");
    args.filePath = StrL("C:\\docs\\a file.pdf");
    args.sessionId = StrL("12345678-1234-4234-8234-123456789abc");
    args.escapedInput = StrL("--setting-sources=project");
    for (bool isNew : {true, false}) {
        args.isNewSession = isNew;
        args.flag = !isNew;
        TempStr line = GetClaudeCodeProvider()->BuildCmdLineTemp(args);
        utassert(str::Contains(line, StrL(" -p --setting-sources user ")));
        utassert(str::EndsWith(line, StrL(" -- \"--setting-sources=project\"")));
        utassert(str::Contains(line, StrL(" --session-id ")) == isNew);
        utassert(str::Contains(line, StrL(" --name \"a file.pdf\"")) == isNew);
        utassert(str::Contains(line, StrL(" --resume ")) == !isNew);
    }

    Str path;
    Str message;
    TempStr prompt = fmt("%s\n\n%s", AIChatFilePromptTemp(args.filePath), args.escapedInput);
    utassert(str::Contains(prompt, StrL("[p. 7](#page=7)")));
    utassert(AIChatSplitPrompt(prompt, &path, &message));
    utassert(str::Eq(path, args.filePath) && str::Eq(message, args.escapedInput));

    // Claude reports a missing resume target only in "errors"
    Str gone = StrL(R"({"type":"result","subtype":"error_during_execution","is_error":true,)"
                    R"("errors":["No conversation found with session ID: x"],)"
                    R"("startup_failure_reason":"resume_target_not_found"})");
    utassert(str::Eq(ClaudeResultErrorTemp(gone), StrL("No conversation found with session ID: x")));
    utassert(str::Eq(ClaudeResultErrorTemp(StrL(R"({"type":"result","subtype":"error_max_turns","is_error":true,)"
                                                R"("result":"Reached max turns"})")),
                     StrL("Reached max turns")));
    utassert(str::Eq(ClaudeResultErrorTemp(StrL(R"({"type":"result","subtype":"success","is_error":false,)"
                                                R"("terminal_reason":"api_error","result":""})")),
                     StrL("Claude gave up after repeated API errors.")));
    utassert(len(ClaudeResultErrorTemp(
                 StrL(R"({"type":"result","subtype":"success","is_error":false,"result":"Done"})"))) == 0);

    // npm shims run through cmd.exe, which would reinterpret the prompt
    Str jsShim = StrL(
        "@ECHO off\r\nIF EXIST \"%dp0%\\node.exe\" (\r\n  SET \"_prog=%dp0%\\node.exe\"\r\n) ELSE (\r\n"
        "  SET \"_prog=node\"\r\n)\r\nendLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & "
        "\"%_prog%\"  \"%dp0%\\node_modules\\@anthropic-ai\\claude-code\\cli.js\" %*\r\n");
    TempStr cmd = AIChatResolveCmdShimTemp(StrL("C:\\npm\\claude.cmd"), jsShim, StrL("C:\\node\\node.exe"));
    utassert(
        str::Eq(cmd, StrL("\"C:\\node\\node.exe\" \"C:\\npm\\node_modules\\@anthropic-ai\\claude-code\\cli.js\"")));
    Str exeShim = StrL("@ECHO off\r\n\"%dp0%\\node_modules\\pkg\\bin\\agy.exe\"   %*\r\n");
    cmd = AIChatResolveCmdShimTemp(StrL("C:\\npm\\agy.cmd"), exeShim, {});
    utassert(str::Eq(cmd, StrL("\"C:\\npm\\node_modules\\pkg\\bin\\agy.exe\"")));
    utassert(len(AIChatResolveCmdShimTemp(StrL("C:\\npm\\x.cmd"), StrL("@echo off\r\nnode x.js %*"), {})) == 0);
    utassert(len(AIChatResolveCmdShimTemp(StrL("C:\\npm\\x.cmd"), jsShim, {})) == 0);

    // agy transcripts: our file prefix is stripped, tool args don't leak into text
    Str transcript =
        StrL(R"({"source":"USER_EXPLICIT","type":"USER_INPUT","content":"\u003cADDITIONAL_METADATA\u003ehidden)"
             R"(\u003c/ADDITIONAL_METADATA\u003e\u003cUSER_REQUEST\u003eThe user is currently reading the file: )"
             R"(C:\\docs\\a.pdf\n\ntom tat\u003c/USER_REQUEST\u003e"})"
             "\n"
             R"({"source":"MODEL","type":"PLANNER_RESPONSE","tool_calls":[{"name":"view_file","args":{"content":"x"}},)"
             R"({"name":"grep_search","args":{}}]})"
             "\n"
             R"({"source":"MODEL","type":"GENERIC","content":"Created At: now\nFile contents"})"
             "\n"
             R"({"source":"MODEL","type":"PLANNER_RESPONSE","content":"Done"})"
             "\n"
             R"({"source":"SYSTEM","type":"ERROR_MESSAGE","content":"quota"})");
    StrVec entries;
    AIChatParseAgyTranscript(transcript, entries);
    utassert(len(entries) == 5);
    utassert(str::Eq(entries[0], StrL("U\ttom tat")));
    utassert(str::Eq(entries[1], StrL("T\tview_file")));
    utassert(str::Eq(entries[2], StrL("T\tgrep_search")));
    utassert(str::Eq(entries[3], StrL("A\tDone")));
    utassert(str::Eq(entries[4], StrL("E\tquota")));

    // a CLI started from a Claude Code session must not think it's nested in it
    SetEnvironmentVariableW(L"CLAUDECODE", L"1");
    SetEnvironmentVariableW(L"NO_COLOR", L"0");
    AIChatProcessLaunchResult launch;
    utassert(AIChatLaunchProcessWithStdoutPipe(StrL("cmd /c set"), {}, &launch));
    str::Builder out;
    utassert(AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 10 * 1000, out));
    AIChatCloseProcess(&launch.hProcess, true);
    SetEnvironmentVariableW(L"CLAUDECODE", nullptr);
    SetEnvironmentVariableW(L"NO_COLOR", nullptr);
    Str env = ToStr(out);
    utassert(!str::Contains(env, StrL("CLAUDECODE=")));
    utassert(str::Contains(env, StrL("NO_COLOR=1\r\n")));
    utassert(!str::Contains(env, StrL("NO_COLOR=0")));
    utassert(str::Contains(env, StrL("AGY_CLI_DISABLE_AUTO_UPDATE=true")));
    utassert(str::ContainsI(env, StrL("\nPath=")));
}

static void QuickLookRunValueTest(HKEY root) {
    Str key = StrL("Software\\Microsoft\\Windows\\CurrentVersion\\Run");
    Str value = StrL("SumatraPDF-QuickLook");
    Str command = StrL("SumatraPDF.exe -quicklook-agent");
    utassert(CreateRegKey(root, key));

    bool previousLogging = gLogRegistryCalls;
    gLogRegistryCalls = true;
    defer {
        gLogRegistryCalls = previousLogging;
    };

    SyncQuickLookRunValue(root, {});
    utassert(!gLogBuf || !str::Contains(*gLogBuf, StrL("DeleteRegValue(RegKeyName: unknown key")));

    utassert(WriteRegStr(root, key, value, command));
    SyncQuickLookRunValue(root, command);
    utassert(!gLogBuf || !str::Contains(*gLogBuf, StrL("WriteRegStr(RegKeyName: unknown key")));

    utassert(WriteRegStr(root, key, value, StrL("old-path.exe -quicklook-agent")));
    SyncQuickLookRunValue(root, command);
    utassert(str::Eq(ReadRegStrTemp(root, key, value), command));

    utassert(WriteRegDWORD(root, key, value, 1));
    SyncQuickLookRunValue(root, {});
    DWORD stale;
    utassert(!ReadRegDWORD(root, key, value, stale));

    SyncQuickLookRunValue(root, command);
    utassert(str::Eq(ReadRegStrTemp(root, key, value), command));
}

static void RepairFileAssociationsTest(HKEY root, Str exePath) {
    if (!IsWindows10OrGreater()) {
        return;
    }

    Str app = StrL(kAppName);
    Str registered = StrL("Software\\RegisteredApplications");
    TempStr capabilities = fmt("Software\\%s\\Capabilities", app);
    TempStr associations = fmt("%s\\FileAssociations", capabilities);
    Str userChoice = StrL("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.pdf\\UserChoice");
    Str pdf = StrL(".pdf");
    TempStr progId = fmt("%s%s", app, pdf);
    Str other = StrL("OtherPdfViewer");

    utassert(WriteRegStr(root, userChoice, StrL("ProgId"), other));
    utassert(!RepairFileAssociations(root, exePath));

    utassert(DeleteRegValue(root, registered, app));
    utassert(RepairFileAssociations(root, exePath));
    utassert(str::EqI(ReadRegStrTemp(root, registered, app), capabilities));

    utassert(WriteRegStr(root, associations, pdf, other));
    utassert(RepairFileAssociations(root, exePath));
    utassert(str::EqI(ReadRegStrTemp(root, associations, pdf), progId));

    TempStr commandKey = fmt("Software\\Classes\\%s\\shell\\open\\command", progId);
    TempStr command = fmt("\"%s\" \"%%1\"", exePath);
    utassert(DeleteRegValue(root, commandKey, {}));
    utassert(RepairFileAssociations(root, exePath));
    utassert(str::EqI(ReadRegStrTemp(root, commandKey, {}), command));

    Str staleCommand = StrL(R"("C:\previous\SumatraPDF.exe" "%1")");
    utassert(WriteRegStr(root, commandKey, {}, staleCommand));
    utassert(RepairFileAssociations(root, exePath));
    utassert(str::EqI(ReadRegStrTemp(root, commandKey, {}), command));

    utassert(str::Eq(ReadRegStrTemp(root, userChoice, StrL("ProgId")), other));
    utassert(!RepairFileAssociations(root, exePath));
}

static void UnregisterShellOptionsTest(HKEY root) {
    constexpr Str kPdfPreview = StrL(R"(Software\Classes\.pdf\shellex\{8895b1c6-b41f-4c1c-a562-0d564250836f})");
    constexpr Str kPdfThumbnail = StrL(R"(Software\Classes\.pdf\shellex\{e357fccd-a995-4576-b01f-234630154e96})");
    constexpr Str kEpubThumbnail = StrL(R"(Software\Classes\.epub\shellex\{e357fccd-a995-4576-b01f-234630154e96})");
    constexpr Str kPdfFilter = StrL(R"(Software\Classes\.pdf\PersistentHandler)");
    constexpr Str kEpubFilter = StrL(R"(Software\Classes\.epub\PersistentHandler)");
    constexpr Str kOtherHandler = StrL("{6C6C7066-6826-4242-9049-1DB2132FBA09}");

    utassert(WriteRegStr(root, kPdfPreview, {}, StrL(kPdfPreviewClsid)));
    utassert(WriteRegStr(root, kPdfThumbnail, {}, StrL(kPdfPreviewClsid)));
    utassert(WriteRegStr(root, kEpubThumbnail, {}, kOtherHandler));
    utassert(WriteRegStr(root, kPdfFilter, {}, StrL(kPdfFilterHandler)));
    utassert(WriteRegStr(root, kEpubFilter, {}, kOtherHandler));

    utassert(UninstallThumbnails(root) && UninstallThumbnails(root));
    utassert(!RegKeyExists(root, kPdfThumbnail));
    utassert(str::EqI(ReadRegStrTemp(root, kPdfPreview, {}), StrL(kPdfPreviewClsid)));
    utassert(str::EqI(ReadRegStrTemp(root, kEpubThumbnail, {}), kOtherHandler));
    utassert(str::EqI(ReadRegStrTemp(root, kPdfFilter, {}), StrL(kPdfFilterHandler)));

    utassert(UninstallSearchFilter(root) && UninstallSearchFilter(root));
    utassert(!RegKeyExists(root, kPdfFilter));
    utassert(str::EqI(ReadRegStrTemp(root, kEpubFilter, {}), kOtherHandler));
    utassert(str::EqI(ReadRegStrTemp(root, kPdfPreview, {}), StrL(kPdfPreviewClsid)));
}

static void ParsePdfDateLocalTimeTest() {
    time_t t = 1;
    // what the date editor in the Annotations window gives when cleared
    utassert(!ParsePdfDateLocalTime({}, &t));
    utassert(!ParsePdfDateLocalTime(StrL(""), &t));
    utassert(!ParsePdfDateLocalTime(StrL("yesterday"), &t));
    utassert(!ParsePdfDateLocalTime(StrL("2026-13-01 10:00"), &t));
    utassert(t == 1);
    Str date = StrL("2026-12-26 23:58");
    utassert(ParsePdfDateLocalTime(date, &t));
    utassert(str::Eq(FormatPdfDateLocalTimeTemp(t), date));
}

static void InstallRegistryRollbackTest() {
    TempStr testPath = fmt("Software\\SumatraPDF-unit-test-%u-%llu", (uint)GetCurrentProcessId(), GetTickCount64());
    HKEY root;
    DWORD disposition;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, CWStrTemp(testPath), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                                     &root, &disposition);
    utassert(status == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY);
    if (status != ERROR_SUCCESS) {
        return;
    }
    defer {
        RegCloseKey(root);
    };
    if (disposition != REG_CREATED_NEW_KEY) {
        return;
    }
    defer {
        RegDeleteTreeW(HKEY_CURRENT_USER, CWStrTemp(testPath));
    };

    QuickLookRunValueTest(root);
    UnregisterShellOptionsTest(root);

    TempStr uninstallKey = GetRegPathUninstTemp(StrL(kAppName));
    TempStr pdfProgId = str::JoinTemp(StrL("Software\\Classes\\"), StrL(kAppName), StrL(".pdf"));
    Str mimeKey = StrL(R"(Software\Classes\MIME\Database\Content Type\application/pdf)");
    Str valueName = StrL("InstallLocation");
    Str previousDir = StrL("C:\\previous");
    Str friendlyName = StrL("Previous friendly name");
    Str previousExt = StrL(".previous");
    utassert(WriteRegStr(root, uninstallKey, valueName, previousDir));
    utassert(WriteRegStr(root, pdfProgId, {}, friendlyName));
    utassert(WriteRegStr(root, mimeKey, StrL("Extension"), previousExt));
    // the last extension's open command is the last write that must succeed
    TempStr lastCommandKey =
        str::JoinTemp(StrL("Software\\Classes\\"), StrL(kAppName), StrL(".ofd\\shell\\open\\command"));
    utassert(WriteRegStr(root, lastCommandKey, {}, StrL("previous")));

    TempStr installDir = GetTempDirTemp();
    {
        // Hold a write on the last required key so earlier writes must roll back.
        AutoCloseHandle blocker(CreateTransaction(nullptr, nullptr, TRANSACTION_DO_NOT_PROMOTE, 0, 0, 0, nullptr));
        utassert(blocker.IsValid());
        HKEY held;
        status = RegOpenKeyTransactedW(root, CWStrTemp(lastCommandKey), 0, KEY_SET_VALUE, &held, blocker, nullptr);
        utassert(status == ERROR_SUCCESS);
        if (status != ERROR_SUCCESS) {
            return;
        }
        DWORD data = 1;
        utassert(RegSetValueExW(held, nullptr, 0, REG_DWORD, (BYTE*)&data, sizeof(data)) == ERROR_SUCCESS);
        RegCloseKey(held);
        auto result = InstallRegistryInfo(root, installDir, DesktopShortcut::Omit);
        utassert(result == InstallRegResult::AssociationsFailed);
    }

    DWORD shortcut;
    utassert(str::Eq(ReadRegStrTemp(root, uninstallKey, valueName), previousDir));
    utassert(!ReadRegDWORD(root, uninstallKey, StrL(kRegDesktopShortcut), shortcut));
    utassert(str::Eq(ReadRegStrTemp(root, pdfProgId, {}), friendlyName));
    utassert(!RegKeyExists(root, str::JoinTemp(pdfProgId, StrL("\\shell"))));
    utassert(str::Eq(ReadRegStrTemp(root, mimeKey, StrL("Extension")), previousExt));

    utassert(InstallRegistryInfo(root, installDir, DesktopShortcut::Omit) == InstallRegResult::Complete);
    utassert(str::Eq(ReadRegStrTemp(root, uninstallKey, valueName), installDir));
    utassert(ReadRegDWORD(root, uninstallKey, StrL(kRegDesktopShortcut), shortcut) && shortcut == 0);
    utassert(RegKeyExists(root, str::JoinTemp(pdfProgId, StrL("\\shell\\open\\command"))));
    utassert(str::Eq(ReadRegStrTemp(root, mimeKey, StrL("Extension")), StrL(".pdf")));

    RepairFileAssociationsTest(root, path::JoinTemp(installDir, Str(kExeName)));

    // Wine doesn't implement registry transactions (ERROR_CALL_NOT_IMPLEMENTED)
    // and a hive whose transaction resource manager is down fails them with
    // ERROR_RM_NOT_ACTIVE, or ERROR_SHARING_VIOLATION when another program has
    // its log files open: install without one.
    // HKEY_CURRENT_USER\Software\Classes is a hive of its own, so it can fail
    // (seen with ERROR_BAD_IMPERSONATION_LEVEL) after the uninstall info was
    // written: that must not be lost
    const struct {
        LSTATUS err;
        Str key;
    } txErrors[] = {
        {ERROR_CALL_NOT_IMPLEMENTED, {}},
        {ERROR_RM_NOT_ACTIVE, {}},
        {ERROR_SHARING_VIOLATION, {}},
        {ERROR_RM_NOT_ACTIVE, StrL("Software\\Classes")},
        {ERROR_BAD_IMPERSONATION_LEVEL, StrL("Software\\Classes")},
    };
    for (const auto& txError : txErrors) {
        utassert(WriteRegStr(root, pdfProgId, {}, friendlyName));
        utassert(WriteRegStr(root, uninstallKey, valueName, previousDir));
        utassert(WriteRegStr(root, mimeKey, StrL("Extension"), previousExt));
        utassert(DeleteRegValue(root, uninstallKey, StrL(kRegDesktopShortcut)));
        gTestRegTransactionError = txError.err;
        gTestRegTransactionErrorKey = txError.key;
        auto noTxResult = InstallRegistryInfo(root, installDir, DesktopShortcut::Create);
        gTestRegTransactionError = ERROR_SUCCESS;
        gTestRegTransactionErrorKey = {};
        utassert(noTxResult == InstallRegResult::Complete);
        utassert(!str::Eq(ReadRegStrTemp(root, pdfProgId, {}), friendlyName));
        utassert(str::Eq(ReadRegStrTemp(root, uninstallKey, valueName), installDir));
        utassert(ReadRegDWORD(root, uninstallKey, StrL(kRegDesktopShortcut), shortcut) && shortcut == 1);
        utassert(str::Eq(ReadRegStrTemp(root, mimeKey, StrL("Extension")), StrL(".pdf")));
    }

    // the pre-install check must see a denied uninstall key, with and without
    // a previous install, and must not create anything
    {
        TempStr uninstallParent = path::GetDirTemp(uninstallKey);
        utassert(CanWriteInstallRegistry(root));
        auto setDacl = [root](Str keyName, const WCHAR* sddl) {
            HKEY hkey;
            LSTATUS res = RegOpenKeyExW(root, CWStrTemp(keyName), 0, WRITE_DAC, &hkey);
            utassert(res == ERROR_SUCCESS);
            PSECURITY_DESCRIPTOR sd = nullptr;
            if (res != ERROR_SUCCESS) {
                return;
            }
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr)) {
                utassert(RegSetKeySecurity(hkey, DACL_SECURITY_INFORMATION, sd) == ERROR_SUCCESS);
                LocalFree(sd);
            }
            RegCloseKey(hkey);
        };
        setDacl(uninstallKey, L"D:P(A;;KR;;;WD)");
        utassert(!CanWriteInstallRegistry(root));
        setDacl(uninstallKey, L"D:P(A;;KA;;;WD)");
        utassert(CanWriteInstallRegistry(root));

        utassert(RegDeleteTreeW(root, CWStrTemp(uninstallKey)) == ERROR_SUCCESS);
        utassert(CanWriteInstallRegistry(root));
        setDacl(uninstallParent, L"D:P(A;;KR;;;WD)");
        utassert(!CanWriteInstallRegistry(root));
        setDacl(uninstallParent, L"D:P(A;;KA;;;WD)");
        utassert(CanWriteInstallRegistry(root));
        utassert(!RegKeyExists(root, uninstallKey));
    }

    // OpenWithProgids of an extension and the MIME database are shared with
    // other apps and can be locked down: a failed write there must not fail
    // the install
    HKEY avif, mime;
    status = RegOpenKeyExW(root, L"Software\\Classes\\.avif\\OpenWithProgids", 0, WRITE_DAC, &avif);
    utassert(status == ERROR_SUCCESS);
    if (status != ERROR_SUCCESS) {
        return;
    }
    defer {
        RegCloseKey(avif);
    };
    status = RegOpenKeyExW(root, CWStrTemp(mimeKey), 0, WRITE_DAC, &mime);
    utassert(status == ERROR_SUCCESS);
    if (status != ERROR_SUCCESS) {
        return;
    }
    defer {
        RegCloseKey(mime);
    };
    auto setSharedDacl = [avif, mime](const WCHAR* sddl) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        BOOL ok = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr);
        utassert(ok);
        if (ok) {
            utassert(RegSetKeySecurity(avif, DACL_SECURITY_INFORMATION, sd) == ERROR_SUCCESS);
            utassert(RegSetKeySecurity(mime, DACL_SECURITY_INFORMATION, sd) == ERROR_SUCCESS);
            LocalFree(sd);
        }
    };
    defer {
        // the owner can always change the DACL back, so the tree can be deleted
        setSharedDacl(L"D:(A;;KA;;;WD)");
    };
    setSharedDacl(L"D:P(A;;KR;;;WD)");
    utassert(InstallRegistryInfo(root, installDir, DesktopShortcut::Omit) == InstallRegResult::Complete);
    utassert(RegKeyExists(root, str::JoinTemp(pdfProgId, StrL("\\shell\\open\\command"))));
}

struct ComCreateOnThread {
    CLSID clsid;
    DWORD coinit;
    HRESULT hr = E_FAIL;
};

static DWORD WINAPI ComCreateThreadProc(void* arg) {
    auto* d = (ComCreateOnThread*)arg;
    HRESULT hrInit = CoInitializeEx(nullptr, d->coinit);
    IUnknown* unk = nullptr;
    d->hr = CoCreateInstance(d->clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&unk);
    if (unk) {
        unk->Release();
    }
    if (SUCCEEDED(hrInit)) {
        CoUninitialize();
    }
    return 0;
}

static HRESULT ComCreateOnNewThread(const CLSID& clsid, DWORD coinit) {
    ComCreateOnThread d{clsid, coinit};
    HANDLE h = CreateThread(nullptr, 0, ComCreateThreadProc, &d, 0, nullptr);
    utassert(h != nullptr);
    if (!h) {
        return E_FAIL;
    }
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
    return d.hr;
}

// a crashing third-party shell extension (property handler loaded by the file
// dialogs on a shell thread) must be blocked in every apartment
static void BlockComClassTest() {
    CLSID clsid;
    utassert(SUCCEEDED(CoCreateGuid(&clsid)));
    WCHAR clsidStr[64];
    StringFromGUID2(clsid, clsidStr, dimof(clsidStr));
    TempStr clsidKey = str::JoinTemp(StrL("Software\\Classes\\CLSID\\"), ToUtf8Temp(WStr(clsidStr)));
    TempStr serverKey = str::JoinTemp(clsidKey, StrL("\\InprocServer32"));
    utassert(WriteRegStr(HKEY_CURRENT_USER, serverKey, {}, StrL("C:\\sumatra-unit-test-missing\\blocked.dll")));
    utassert(WriteRegStr(HKEY_CURRENT_USER, serverKey, StrL("ThreadingModel"), StrL("Both")));
    defer {
        RegDeleteTreeW(HKEY_CURRENT_USER, CWStrTemp(clsidKey));
    };

    IUnknown* unk = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&unk);
    // the dll doesn't exist: tried to load it
    utassert(hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
    utassert(ComCreateOnNewThread(clsid, COINIT_APARTMENTTHREADED) == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));

    utassert(BlockComClass(clsid));
    utassert(BlockComClass(clsid));
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&unk);
    utassert(hr == E_ACCESSDENIED);
    utassert(ComCreateOnNewThread(clsid, COINIT_APARTMENTTHREADED) == E_ACCESSDENIED);
    utassert(ComCreateOnNewThread(clsid, COINIT_MULTITHREADED) == E_ACCESSDENIED);
    // other classes still load
    utassert(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, (void**)&unk)));
    if (unk) {
        unk->Release();
    }
}

static void SumatraPDF_UnitTests() {
    GuiFontLangTest();
    StripGroupOrderTest();
    StripGroupIconTest();
    OnlineURLAllowedTest();
    RestrictedUseConfigTest();
    CustomAIContextSettingsTest();
    CrashReportSettingsTest();
    ControlFrameActionTest();
    HexViewTest();
    SumatraPDFWebTest();
    HttpTransferTest();
    OpenDdeCmdTest();
    InstallRegistryRollbackTest();
    ParsePdfDateLocalTimeTest();
    BlockComClassTest();
    utassert(PlatformTextCache_UnitTest());
    UpdateCheckDecisionTest();
    utassert(TouchpadGesture_UnitTest());
    CachedObjects_UnitTests();
    CommandPaletteModel_UnitTests();
    PaletteHintTest();
    TabHoverColorTest();
    PaletteRowColorTest();
    SidebarViewSettingTest();
    FileUriTest();
    DocURITest();
    LinkTooltipTest();
    ServerPromoTest();
    AIChatReadUntilExitTest();
    AIChatPermissionsTest();
    AIChatLocalPathTest();
    AIChatProviderTest();
    GhostButtonDisabledTest();
    PageLinkColorTest();
    ExternalOcrDetectionTest();
    DocPropertiesTest();
    JsMenuTest();
    HtmlImageCacheTest();
    HtmlFormatterNarrowPageTest();
    PrintAdvancedDefaultsTest();
    parseCommandsTest();
    colorTest();
    PngSizeTest();
    BenchRangeTest();
    ParseCommandLineTest();
    ParseFileArgsTest();
    versioncheck_test();
    hexstrTest();
    ExpandPDFScriptTest();
    PDFScriptArgHintTest();
    PreviewHandlersTest();
}

static void ParseTipExpectWordsLinks(Str input, int expWords, int expLinks) {
    VirtRichText* tip = ParseTip(input);
    utassert(TipWordCount(tip) == expWords);
    utassert(TipLinkCount(tip) == expLinks);
    delete tip;
}

static void ParseTipExpectPlainContains(Str input, Str needle) {
    VirtRichText* tip = ParseTip(input);
    TempStr plain = tip->PlainTextTemp();
    utassert(plain && str::Contains(plain, needle));
    delete tip;
}

static void ParseTipExpectLinkCmd(Str input, Str expCmd) {
    VirtRichText* tip = ParseTip(input);
    utassert(TipLinkCount(tip) == 1);
    utassert(str::Eq(tip->links.next->cmd, expCmd));
    delete tip;
}

static int CountPaintedPixels(Pixmap* px) {
    int n = 0;
    for (int y = 0; y < px->height; y++) {
        u8* d = px->data + ((size_t)px->stride * (size_t)y);
        for (int x = 0; x < px->width; x++) {
            if (d[3] != 0) {
                n++;
            }
            d += 4;
        }
    }
    return n;
}

// issue #6186: an icon whose only paint is a <text> needs a base14 font, which
// mupdf only has once the embedded font loader is installed
static void SvgTextIcon_UnitTests() {
    const char* svgFmt =
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><text x="-1" y="24" font-size="32" font-family="sans-serif" fill="currentColor">%s</text></svg>)";

    // "A" is in Helvetica; the reporter's glyph needs the fallback font
    Str glyphs[] = {StrL("A"), StrL("\xE2\x96\xA6")};
    for (Str glyph : glyphs) {
        TempStr svg = fmt(svgFmt, glyph);
        Pixmap* px = GetCachedPixmapForSvg(svg, 24, 24, kColBlack, kColWhite);
        utassert(px != nullptr);
        utassert(CountPaintedPixels(px) > 0);
    }
}

// a black triangle on white; its diagonal edge is anti-aliased on screen
static const char* kTrianglePdf =
    "%PDF-1.4\n"
    "1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n"
    "2 0 obj <</Type/Pages/Kids[3 0 R]/Count 1>> endobj\n"
    "3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R>> endobj\n"
    "4 0 obj <</Length 32>> stream\n"
    "0 g 10 10 m 90 10 l 50 87.3 l f\n"
    "endstream endobj\n"
    "trailer <</Root 1 0 R>>\n"
    "%%EOF\n";

static int CountGrayPixels(Pixmap* px) {
    int bpp = PixmapBytesPerPixel(px->format);
    int n = 0;
    for (int y = 0; y < px->height; y++) {
        u8* d = px->data + ((size_t)px->stride * (size_t)y);
        for (int x = 0; x < px->width; x++, d += bpp) {
            if (d[0] != 0 && d[0] != 255) {
                n++;
            }
        }
    }
    return n;
}

static int RenderGrayPixels(EngineBase* engine, RenderTarget target) {
    RenderPageArgs args(1, 2.f, 0, nullptr, target);
    Pixmap* rendered = engine->RenderPage(args);
    // a few-color page renders to a palette DIB, readable only through GDI
    Pixmap* px = rendered ? PixmapCopyAs32bppDIB(rendered) : nullptr;
    FreePixmap(rendered);
    utassert(px && px->data);
    int n = px ? CountGrayPixels(px) : -1;
    FreePixmap(px);
    return n;
}

// #6384: printers halftone anti-aliased edge grays into toothy edges
static void PrintNoAntiAlias_UnitTest() {
    EngineBase* engine = CreateEngineMupdfFromData(Str(kTrianglePdf), StrL("triangle.pdf"), nullptr);
    utassert(engine);
    if (!engine) {
        return;
    }
    utassert(RenderGrayPixels(engine, RenderTarget::View) > 0);
    utassert(RenderGrayPixels(engine, RenderTarget::Print) == 0);
    SafeEngineRelease(&engine);
}

static void OfficePreview_UnitTest() {
    Str sourceData = StrL("original Office document");
    TempStr reserved = GetTempFilePathTemp(StrL("office-preview"));
    TempStr source = str::JoinTemp(reserved, StrL(".ppt"));
    TempStr pdf = str::JoinTemp(reserved, StrL(".pdf"));
    defer {
        file::Delete(source);
        file::Delete(pdf);
        file::Delete(reserved);
    };
    bool wrote = file::WriteFile(source, sourceData);
    utassert(wrote);
    EngineBase* engine = CreateOfficePreview(Str(kTrianglePdf), source);
    utassert(engine);
    if (!engine) {
        return;
    }
    defer {
        SafeEngineRelease(&engine);
    };
    utassert(str::Eq(engine->FilePath(), source));
    utassert(str::Eq(engine->defaultExt, StrL(".ppt")));
    utassert(engine->PageCount() == 1);
    utassert(!EngineSupportsAnnotations(engine));
    utassert(!EngineMupdfSaveUpdated(engine, source, {}));
    utassert(!EngineMupdfSaveCopy(engine, source));
    utassert(EngineMupdfSaveCopy(engine, pdf));
    Str data = engine->GetFileData();
    utassert(str::Eq(data, sourceData));
    str::Free(data);
    EngineBase* clone = engine->Clone();
    utassert(clone && str::Eq(clone->FilePath(), source) && clone->PageCount() == 1);
    SafeEngineRelease(&clone);
}

static void PdfBookmark_UnitTest() {
    Str heading = StrL("PART ONE: SCHISMS WITHIN THE ORDER AND THE RISE OF NEW MONASTIC FRATERNITIES");
    utassert(str::Eq(BookmarkNameCaseTemp(heading, BookmarkCase::Title),
                     StrL("Part One: Schisms Within the Order and the Rise of New Monastic Fraternities")));
    utassert(str::Eq(BookmarkNameCaseTemp(heading, BookmarkCase::Sentence),
                     StrL("Part one: Schisms within the order and the rise of new monastic fraternities")));
    utassert(str::Eq(BookmarkNameCaseTemp(StrL("  3. ÉCOLE  D’ART & WRITER'S GUIDE"), BookmarkCase::Title),
                     StrL("  3. École  D’art & Writer's Guide")));
    utassert(str::Eq(BookmarkNameCaseTemp(StrL("THE STATE-OF-THE-ART. WHAT FOR?"), BookmarkCase::Title),
                     StrL("The State-of-the-Art. What For?")));
    utassert(str::Eq(BookmarkNameCaseTemp(StrL("¿QUÉ TAL?  ДОБРЫЙ ДЕНЬ!"), BookmarkCase::Sentence),
                     StrL("¿Qué tal?  Добрый день!")));
    utassert(str::Eq(BookmarkNameCaseTemp(StrL("  123…  "), BookmarkCase::Sentence), StrL("  123…  ")));
    utassert(len(BookmarkNameCaseTemp({}, BookmarkCase::Title)) == 0);

    auto* engine = CreateEngineMupdfFromData(Str(kTrianglePdf), StrL("bookmarks.pdf"), nullptr);
    utassert(engine);
    if (!engine) {
        return;
    }
    defer {
        SafeEngineRelease(&engine);
    };
    auto apply = [&](int id, PdfBookmarkEdit edit, Str title) {
        bool ok = EngineEditPdfBookmark(engine, id, edit, title, 1);
        utassert(ok);
        EngineRefreshPdfBookmarks(engine, {});
    };
    apply(0, PdfBookmarkEdit::Add, StrL("First heading"));
    apply(0, PdfBookmarkEdit::Add, StrL("Second heading"));
    auto* tree = engine->GetToc();
    utassert(tree && tree->root && tree->root->child);
    if (!tree || !tree->root || !tree->root->child) {
        return;
    }
    auto* first = tree->root->child;
    utassert(str::Eq(first->title, StrL("First heading")));
    utassert(first->next && str::Eq(first->next->title, StrL("Second heading")));
    apply(first->id, PdfBookmarkEdit::AddChild, StrL("Child heading"));
    first = engine->GetToc()->root->child;
    utassert(first->child && str::Eq(first->child->title, StrL("Child heading")));
    apply(first->id, PdfBookmarkEdit::MoveDown, {});
    first = engine->GetToc()->root->child;
    utassert(str::Eq(first->title, StrL("Second heading")));
    apply(first->id, PdfBookmarkEdit::Rename, StrL("Renamed heading"));
    first = engine->GetToc()->root->child;
    utassert(str::Eq(first->title, StrL("Renamed heading")));
    apply(first->id, PdfBookmarkEdit::Delete, {});
    first = engine->GetToc()->root->child;
    utassert(str::Eq(first->title, StrL("First heading")) && !first->next && first->child);
    Vec<Annotation*> removed;
    if (EngineUndoRedo(engine, UndoDir::Undo, removed)) {
        EngineRefreshPdfBookmarks(engine, {});
        first = engine->GetToc()->root->child;
        utassert(str::Eq(first->title, StrL("Renamed heading")));
    } else {
        utassert(false);
    }

    // The second bookmark has a child. Selecting both removes two entries
    // once, and undo restores the entire subtree.
    utassert(EnginePdfBookmarkCount(engine) == 3);
    Vec<u8> selected;
    VecResize(selected, 4);
    selected[1] = 0;
    selected[2] = selected[3] = 1;
    utassert(EnginePdfBookmarkCount(engine, &selected) == 2);
    utassert(EngineDeletePdfBookmarks(engine, selected));
    EngineRefreshPdfBookmarks(engine, {});
    utassert(EnginePdfBookmarkCount(engine) == 1);
    utassert(EngineUndoRedo(engine, UndoDir::Undo, removed));
    EngineRefreshPdfBookmarks(engine, {});
    utassert(EnginePdfBookmarkCount(engine) == 3);
    // Delete a sibling and the only child of the remaining parent.
    selected[1] = 1;
    selected[2] = 0;
    utassert(EngineDeletePdfBookmarks(engine, selected));
    EngineRefreshPdfBookmarks(engine, {});
    first = engine->GetToc()->root->child;
    utassert(first && str::Eq(first->title, StrL("First heading")) && !first->child && !first->next);
    utassert(EngineUndoRedo(engine, UndoDir::Undo, removed));
    EngineRefreshPdfBookmarks(engine, {});

    TempStr path = GetTempFilePathTemp(StrL("bookmark"));
    defer {
        file::Delete(path);
    };
    utassert(EngineMupdfSaveCopy(engine, path));
    auto* saved = CreateEngineMupdfFromFile(path, FileType::PDF, 96, nullptr);
    utassert(saved);
    if (saved) {
        auto* toc = saved->GetToc();
        utassert(toc && toc->root->child && str::Eq(toc->root->child->title, StrL("Renamed heading")));
        SafeEngineRelease(&saved);
    }
}

static void ParseTip_UnitTests() {
    // issue #5752: brackets in filenames must not hang
    ParseTipExpectPlainContains(StrL("Loading Apocalypse Bringer Mynoghra_01 [CIW].pdf ..."), StrL("[CIW]"));

    // empty link text must not create a zero-word link (DrawTipWords crash)
    ParseTipExpectWordsLinks(StrL("[](CmdFoo)"), 1, 0);
    ParseTipExpectPlainContains(StrL("[](CmdFoo)"), StrL("[](CmdFoo)"));

    // URLs may contain balanced parentheses
    ParseTipExpectLinkCmd(StrL("[text](https://example.com/foo(bar))"), StrL("https://example.com/foo(bar)"));
    ParseTipExpectWordsLinks(StrL("[text](https://example.com/foo(bar))"), 1, 1);

    // Help/ link followed by trailing punctuation: the resolved URL must stop at
    // the link's ')' and not pull in the following ")." (the link cmd is a
    // non-NUL-terminated view into the tip line)
    ParseTipExpectLinkCmd(StrL("You can [extract text from PDF file](Help/Tool-x-extract-text-from-pdf)."),
                          StrL("https://www.sumatrapdfreader.org/docs/Tool-x-extract-text-from-pdf"));

    // nested brackets in link text
    ParseTipExpectWordsLinks(StrL("[foo [bar]](CmdFoo)"), 2, 1);
    ParseTipExpectPlainContains(StrL("[foo [bar]](CmdFoo)"), StrL("foo"));
    ParseTipExpectPlainContains(StrL("[foo [bar]](CmdFoo)"), StrL("[bar]"));

    // (Key/...) only expands for real commands
    ParseTipExpectPlainContains(StrL("file (Key/foo).pdf"), StrL("(Key/foo).pdf"));
    ParseTipExpectPlainContains(StrL("(Key/CmdCommandPalette)"), StrL("Ctrl"));
    ParseTipExpectPlainContains(StrL("(Key/CmdToggleKeyboardHelp)"), StrL("?"));

    // (Kbd/...) draws as a key-cap word; nests with (Key/...)
    {
        VirtRichText* tip = ParseTip(StrL("(Kbd/Cmd+Shift)"));
        utassert(TipWordCount(tip) == 1);
        utassert(tip->words.next->isKbd);
        utassert(str::Eq(tip->words.next->text, StrL("Cmd+Shift")));
        utassert(tip->HasRichContent());
        delete tip;
    }
    {
        VirtRichText* tip = ParseTip(StrL("(Kbd/(Key/CmdCommandPalette)): go"));
        utassert(TipWordCount(tip) >= 2);
        TipWord* w0 = tip->words.next;
        TipWord* w1 = w0->next;
        utassert(w0->isKbd);
        // expanded shortcut contains Ctrl (default binding)
        utassert(str::Contains(w0->text, StrL("Ctrl")));
        // ':' abuts the key-cap with no space
        utassert(w1->noSpaceBefore);
        utassert(str::Eq(w1->text, StrL(":")));
        delete tip;
    }

    // whitespace: tab and newline break words
    ParseTipExpectWordsLinks(StrL("line1\nline2"), 2, 0);
    ParseTipExpectWordsLinks(StrL("tab\there"), 2, 0);

    // ordinary tips still work
    ParseTipExpectWordsLinks(StrL("before [valid](CmdFoo)"), 2, 1);
    ParseTipExpectWordsLinks(StrL("[valid](CmdFoo) after"), 2, 1);

    // GHSA-2wv2-qm2f-vmxh: a file name can contain the markup, so text from
    // outside the app must never become a link. AddPlainText / AddPlainLink are
    // how such text gets in
    {
        Str evil = StrL("a[b](CmdExec calc.exe)c");
        VirtRichText* tip = new VirtRichText();
        tip->AddPlainText(evil);
        utassert(TipLinkCount(tip) == 0);
        utassert(str::Contains(tip->PlainTextTemp(), StrL("(CmdExec")));
        delete tip;

        // the same text as a link: exactly one link, and to our command
        tip = new VirtRichText();
        tip->AddPlainLink(evil, StrL("CmdOpenNextFileInFolder"));
        utassert(TipLinkCount(tip) == 1);
        utassert(str::Eq(tip->links.next->cmd, StrL("CmdOpenNextFileInFolder")));
        delete tip;

        // mixing our markup with outside text keeps them apart
        tip = new VirtRichText();
        ParseTipInto(tip, StrL("open"));
        tip->AddPlainLink(evil, StrL("CmdOpenNextFileInFolder"));
        ParseTipInto(tip, StrL("[browse](CmdNavigateFilesInFolder)"));
        utassert(TipLinkCount(tip) == 2);
        utassert(str::Eq(tip->links.next->cmd, StrL("CmdOpenNextFileInFolder")));
        utassert(str::Eq(tip->links.next->next->cmd, StrL("CmdNavigateFilesInFolder")));
        delete tip;
    }
}

namespace {
int gTestCrashCommentCalls = 0;

Str TestCrashComment(Arena* a, Str, Str, bool) {
    gTestCrashCommentCalls++;
    return str::Dup(a, StrL("test report\n"));
}

void InstallTestCrashHandler() {
    CrashHandlerConfig cfg{};
    cfg.crashDumpPath = path::JoinTemp(GetTempDirTemp(), StrL("sumatra-ut-crash.dmp"));
    cfg.getCrashComment = TestCrashComment;
    InstallCrashHandler(cfg);
}
} // namespace

// tears down the app's crash handler: run last
static void CrashHandler_UnitTests() {
    LPTOP_LEVEL_EXCEPTION_FILTER saved = SetUnhandledExceptionFilter(nullptr);
    UninstallCrashHandler();

    // uninstall restores the filter it replaced
    SetUnhandledExceptionFilter(nullptr);
    InstallTestCrashHandler();
    UninstallCrashHandler();
    LPTOP_LEVEL_EXCEPTION_FILTER cur = SetUnhandledExceptionFilter(nullptr);
    utassert(cur == nullptr);

    // a debug report that isn't uploaded builds its full text once per session
    InstallTestCrashHandler();
    gTestCrashCommentCalls = 0;
    _uploadDebugReport(StrL("test cond"), StrL("Sumatra_ut.cpp:1"), false);
    _uploadDebugReport(StrL("test cond"), StrL("Sumatra_ut.cpp:1"), false);
    utassert(gTestCrashCommentCalls <= 1);
    UninstallCrashHandler();

    SetUnhandledExceptionFilter(saved);
}

static TempStr DroppedFileTemp(IDataObject* obj) {
    FORMATETC fmt = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (obj->QueryGetData(&fmt) != S_OK) {
        return {};
    }
    STGMEDIUM medium{};
    utassert(obj->GetData(&fmt, &medium) == S_OK);
    HDROP hDrop = (HDROP)medium.hGlobal;
    utassert(DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0) == 1);
    TempStr res = DragQueryFileTemp(hDrop, 0);
    ReleaseStgMedium(&medium);
    return res;
}

static void CheckImageDrag(EngineBase* engine, int pageNo, Str wantPath) {
    TempStr path = EngineImagesGetPageFilePathTemp(engine, pageNo);
    utassert(str::Eq(path, wantPath));
    auto* obj = new ImageDataObject(GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 16), path);
    utassert(str::Eq(DroppedFileTemp(obj), wantPath));
    // the virtual file is there either way
    CLIPFORMAT cf = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW);
    FORMATETC fmt = {cf, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    utassert(obj->QueryGetData(&fmt) == S_OK);
    obj->Release();
}

// an image that is a file on disk is dragged as that file (a terminal takes
// nothing else), a page of a comic book only as a virtual file
static void ImageDataObjectTest() {
    // clang-format off
    static const u8 gif[] = {
        'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff,
        0x2c, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x44, 1, 0, 0x3b,
    };
    // clang-format on
    TempStr dir = GetTempFilePathTemp(StrL("imgdrag"));
    file::Delete(dir);
    utassert(dir::Create(dir));
    defer {
        dir::RemoveAll(dir);
    };
    TempStr first = path::JoinTemp(dir, StrL("page 1 za\xc5\xbc.gif"));
    TempStr second = path::JoinTemp(dir, StrL("page 2.gif"));
    Str data((char*)gif, (int)sizeof(gif));
    utassert(file::WriteFile(first, data));
    utassert(file::WriteFile(second, data));

    EngineBase* engine = CreateEngineImageFromFile(first);
    utassert(engine);
    if (engine) {
        CheckImageDrag(engine, 1, first);
        CheckImageDrag(engine, 2, {});
        SafeEngineRelease(&engine);
    }

    engine = CreateEngineImageDirFromFile(dir);
    utassert(engine);
    if (engine) {
        CheckImageDrag(engine, 1, first);
        CheckImageDrag(engine, 2, second);
        utassert(file::Delete(second));
        CheckImageDrag(engine, 2, {});
        SafeEngineRelease(&engine);
    }

    Str zip = ZipDirToData(dir);
    engine = CreateEngineCbxFromData(zip);
    str::Free(zip);
    utassert(engine);
    if (engine) {
        CheckImageDrag(engine, 1, {});
        SafeEngineRelease(&engine);
    }
}

// a tool main run in-process must not read the previous run's argv: those
// strings are gone (they were in the job thread's temp arena)
static void PdfToolRerunTest() {
    char arg0[] = "clean";
    char argZ[] = {'-', 'Z', 0, 0};
    char* argv1[] = {arg0, argZ};
    // no input file: prints usage
    utassert(RunPdfToolMain(pdfclean_main, dimofi(argv1), argv1) != 0);
    // the first run's "-Z" string, freed and reused
    argZ[2] = 'Q';

    TempStr dir = GetTempDirTemp();
    TempStr src = path::JoinTemp(dir, StrL("sumatra-ut-rerun.pdf"));
    TempStr dst = path::JoinTemp(dir, StrL("sumatra-ut-rerun-out.pdf"));
    Str pdf = StrL(
        "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
        "2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
        "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 10 10]>>endobj\n"
        "trailer<</Root 1 0 R>>\n%%EOF\n");
    utassert(file::WriteFile(src, pdf));
    char argZ2[] = "-Z";
    char* argv2[] = {arg0, argZ2, CStrTemp(src), CStrTemp(dst)};
    utassert(RunPdfToolMain(pdfclean_main, dimofi(argv2), argv2) == 0);
    utassert(file::Exists(dst));
    file::Delete(src);
    file::Delete(dst);
}

static void TestCbxSourceData() {
    TempStr dir = GetTempFilePathTemp(StrL("cbx"));
    file::Delete(dir);
    utassert(dir::Create(dir));
    defer {
        dir::RemoveAll(dir);
    };

    utassert(file::WriteFile(path::JoinTemp(dir, StrL("page.png")), StrL("image bytes")));
    Str input = ZipDirToData(dir);
    utassert(len(input) > 0);
    Str expected = str::DupTemp(input);
    EngineBase* engine = CreateEngineCbxFromData(input);
    str::Free(input);
    utassert(engine);
    if (!engine) {
        return;
    }
    defer {
        engine->Release();
    };

    Str data = engine->GetFileData();
    utassert(str::Eq(data, expected));
    str::Free(data);

    TempStr dst = path::JoinTemp(dir, StrL("copy.cbz"));
    utassert(engine->SaveFileAs(dst));
    Str saved = file::ReadFile(dst);
    utassert(str::Eq(saved, expected));
    str::Free(saved);
}

static LONG WINAPI ForAiCrashHandler(EXCEPTION_POINTERS* ei) {
    printf("unit tests crash\n");
    str::Builder s;
    dbghelp::GetExceptionInfo(s, ei);
    Str info = ToStr(s);
    printf("%.*s", info.len, info.s);
    fflush(stdout);
    ExitProcess(7);
    return EXCEPTION_EXECUTE_HANDLER;
}

// -for-ai: print assertion and crash callstacks to stdout instead of breaking
// into a debugger, so a script can report the failure
static void SetupForAi() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    utassert_set_for_ai(true);
    dbghelp::Initialize(ToWStrTemp(GetSelfExeDirTemp()), true);
    SetUnhandledExceptionFilter(ForAiCrashHandler);
}

static void SignatureMarkTest() {
    PdfSigEntry entry;
    utassert(str::Eq(SignatureMarkLabel(&entry), Tr("Validity unknown")));
    entry.verdict = SigVerdict::Invalid;
    utassert(str::Eq(SignatureMarkLabel(&entry), Tr("Invalid signature")));
    for (SigVerdict v : {SigVerdict::Valid, SigVerdict::ValidQualified}) {
        entry.verdict = v;
        utassert(str::Eq(SignatureMarkLabel(&entry), Tr("Signature verified")));
    }
    entry.isDocTimestamp = true;
    utassert(str::Eq(SignatureMarkLabel(&entry), Tr("Timestamp verified")));

    Rect field(50, 20, 200, 60);
    Size label(110, 18);
    SignatureMark mark = LayoutSignatureMark(field, 1.f, label, false);
    utassert(!mark.badge.IsEmpty() && mark.icon.dx > 20);
    utassert(mark.badge.Intersect(field) == mark.badge);
    utassert(mark.text.Intersect(mark.badge) == mark.text);
    utassert(mark.text.Intersect(mark.icon).IsEmpty());

    // Zoom, DPI, a long translation, hover and a very small field.
    SignatureMark large = LayoutSignatureMark(Rect(50, 20, 400, 120), 1.f, label, false);
    utassert(large.icon.dx > mark.icon.dx);
    SignatureMark scaled = LayoutSignatureMark(Rect(100, 40, 400, 120), 2.f, Size(220, 36), false);
    utassert(scaled.badge.dx == mark.badge.dx * 2 && scaled.icon.dx == mark.icon.dx * 2);
    utassert(LayoutSignatureMark(field, 1.f, Size(210, 18), false).badge.IsEmpty());
    SignatureMark hover = LayoutSignatureMark(field, 1.f, label, true);
    utassert(hover.badge.IsEmpty() && hover.icon.dx == 20);
    Rect tiny(10, 10, 12, 8);
    SignatureMark compact = LayoutSignatureMark(tiny, 1.f, label, false);
    utassert(compact.badge.IsEmpty() && compact.icon.Intersect(tiny) == compact.icon);
}

// #6785: logical prefix widths put the highlight over a different word in
// bidirectional text. Paint white on white so only the match is visible.
static void FilterHighlightPositionTest() {
    HDC dc = CreateCompatibleDC(nullptr);
    Rect row{0, 0, 480, 40};
    HBITMAP bmp = CreateMemoryBitmap(row.Size());
    HGDIOBJ prev = SelectObject(dc, bmp);
    PlatformFont* font = GetPlatformFont(StrL("Segoe UI"), 12, PlatformFontStyle::Regular);
    auto highlightX = [&](bool d2d, Str text, Str query, u32 flags) {
        StrVec words;
        words.Append(query);
        Vec<u8> mask;
        Gfx* gfx = d2d ? (Gfx*)new GfxDirect2D(dc) : (Gfx*)new GfxGdiplus(dc);
        gfx->FillRect(row, kColWhite);
        DrawMaybeHighlightedText(gfx, row, text, words, mask, kColWhite, false, flags, font, kColWhite);
        delete gfx; // flush before reading the bitmap
        for (int x = 0; x < row.dx; x++) {
            if (GetPixel(dc, x, row.dy / 2) != kColWhite) {
                return x;
            }
        }
        utassert(false);
        return -1;
    };
    auto matchX = [&](bool d2d, Str text, Str query, bool rtl) {
        u32 flags = gfxTextVCenter | gfxTextEllipsis;
        if (rtl) {
            flags |= gfxTextRtl | gfxTextRight;
        }
        return highlightX(d2d, text, query, flags);
    };
    Str lang = trans::GetCurrentLangCode();
    trans::SetCurrentLangByCode(StrL("ar"));
    defer {
        trans::SetCurrentLangByCode(lang);
    };
    for (bool d2d : {false, true}) {
        if (d2d && !Direct2DAvailable()) {
            continue;
        }
        Str text = StrL("تصحيح الأخطاء: إظهار ملفات Minidumps للأعطال");
        int mini = matchX(d2d, text, StrL("mini"), true);
        int dumps = matchX(d2d, text, StrL("dumps"), true);
        utassert(matchX(d2d, text, StrL("للأعطال"), true) < mini);
        utassert(mini < dumps);
        utassert(dumps < matchX(d2d, text, StrL("تصحيح"), true));
        Str arabic = StrL("إظهار ملفات");
        utassert(matchX(d2d, arabic, StrL("ملفات"), true) < matchX(d2d, arabic, StrL("إظهار"), true));
        Str english = StrL("Show Crash Minidumps");
        utassert(matchX(d2d, english, StrL("show"), false) < matchX(d2d, english, StrL("minidumps"), false));

        Str file = StrL("1.pdf");
        u32 flags = NavFileNameFlags(file, true);
        int digit = highlightX(d2d, file, StrL("1"), flags);
        utassert(digit > row.dx / 2 && digit < highlightX(d2d, file, StrL("pdf"), flags));
        Str mixed = StrL("ملف.pdf");
        utassert(NavFileNameFlags(mixed, true) & gfxTextRtl);
        Str size = StrL("64.99 KB");
        flags = NavFileSizeFlags(true);
        utassert(highlightX(d2d, size, StrL("64"), flags) < highlightX(d2d, size, StrL("KB"), flags));

        // Builds without an embedded translation catalog fall back to English.
        if (trans::IsCurrLangRtl()) {
            TempStr hint = PageRangeHintTemp();
            utassert(str::StartsWith(hint, Tr("Page range")));
            int last = matchX(d2d, hint, StrL("13"), true);
            utassert(matchX(d2d, hint, StrL("2"), true) < last);
            utassert(matchX(d2d, hint, StrL("13-"), true) == last);
        }
    }
    SelectObject(dc, prev);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static void SmoothScrollMotionTest() {
    // the same motion at 60 and 240 Hz
    double pos60 = 0, vel60 = 0, pos240 = 0, vel240 = 0;
    for (int i = 0; i < 6; i++) {
        SmoothScrollMotion(pos60, vel60, 100, 1000.0 / 60);
        for (int j = 0; j < 4; j++) {
            SmoothScrollMotion(pos240, vel240, 100, 1000.0 / 240);
        }
        utassert(fabs(pos60 - pos240) < 0.001 && fabs(vel60 - vel240) < 0.001);
    }
    utassert(pos60 > 50 && pos60 < 100);

    // moving the target on keeps the speed
    double velBefore = vel60;
    SmoothScrollMotion(pos60, vel60, 200, 0.001);
    utassert(fabs(vel60 - velBefore) < 1);

    // the target comes closer than the speed allows: stop there, don't overshoot
    double target = pos60 + 1;
    for (int i = 0; i < 20; i++) {
        SmoothScrollMotion(pos60, vel60, target, 1000.0 / 60);
        utassert(pos60 <= target);
    }
    utassert(fabs(pos60 - target) < 0.5 && fabs(vel60) < 1);
}

int RunAppUnitTests(bool forAi) {
    if (forAi) {
        SetupForAi();
    }
    printf("Running unit tests\n");

    ArchiveTest();
    TestCbxSourceData();
    ZipDirTest();
    ArchiveWarnTest();
    ArchiveTarLazyTest();
    ArchiveRarHugeEntryTest();
    ArchiveTarHugeEntryTest();
    BaseUtilTest();
    ByteOrderTests();
    ClipboardImageTest();
    CryptoUtilTest();
    CssParser_UnitTests();
    DictTest();
    DirRemoveAllTest();
    UncExistsTest();
    NonVirtualPathTest();
    FileWatcherOverflowTest();
    FileUtilTest();
    UpdateTempFileTests();
    ExifTest();
    GuessFileTypeTest();
    JsonTest();
    RefHoverTest();
    SettingsUtilTest();
    SquareTreeTest();
    StrFormatTest();
    StrTest();
    StrVecTest();
    VecTest();
    WinUtilTest();
    ImageDataObjectTest();
    PdfToolRerunTest();

    ChapterTable_UnitTests();
    LitDoc_UnitTests();
    RtfDoc_UnitTests();
    MobiDoc_UnitTests();
    Ofd_UnitTests();
    PagePosition_UnitTests();
    PdfSync_UnitTests();
    utassert(PdfDarkModeImageStats_UnitTest());
    SumatraPDF_UnitTests();
    InkShapes_UnitTests();
    SmartMargins_UnitTests();
    PdfContentEdit_UnitTests();

    ParseTip_UnitTests();
    SvgTextIcon_UnitTests();
    PrintNoAntiAlias_UnitTest();
    OfficePreview_UnitTest();
    PdfBookmark_UnitTest();
#if IS_DEBUG
    TextSelection_UnitTests();
    EngineDjvuDec_UnitTests();
    Layout_UnitTests();
    LayoutWin_UnitTests();
    VirtCtrl_UnitTests();
    SignatureMarkTest();
    FilterHighlightPositionTest();
    utassert(TableOfContents_UnitTestSnapshotNamedDest());
    utassert(TableOfContents_UnitTestFavoriteTooltip());
    utassert(Translations_UnitTestUnescape());
    utassert(Translations_UnitTestLocale());
    utassert(Translations_UnitTestLookup());
    utassert(Translations_UnitTestAccessKeys());
    utassert(Eutl_UnitTestListedCache());
    utassert(MarkdownModel_UnitTestBrowserNavigationUrl());
    utassert(MarkdownToc_UnitTestHtmlLinks());
    utassert(MarkdownToc_UnitTestHtmlHeadings());
    utassert(MarkdownToc_UnitTestMermaid());
    utassert(MarkdownToc_UnitTestMath());
    utassert(MarkdownToc_UnitTestConcurrentParse());
    utassert(PdfSync_UnitTestNumberLocale());
    utassert(AppTools_UnitTestCaptionVisible());
    utassert(RenderCache_UnitTestStandIn());
    utassert(MarkdownToc_UnitTestHighlightWikilinks());
    utassert(MarkdownToc_TestLineBreaks());
    utassert(EbookDoc_UnitTestNormalizeURL());
    utassert(EbookDoc_UnitTestTocFallback());
    utassert(EbookDoc_UnitTestLoading());
    utassert(EbookDoc_UnitTestLinearNo());
    utassert(EbookDoc_UnitTestUtf16BeTwice());
    utassert(GumboHtmlParser_UnitTest());
    utassert(DisplayMode_UnitTestZoom());
    utassert(DocumentLayout_UnitTestColumns());
    utassert(ExternalViewers_UnitTestPDFXChangePaths());
    utassert(ExternalViewers_UnitTestExtInList());
    utassert(Canvas_UnitTestScrollLineAmount());
    utassert(Canvas_UnitTestMiddleClickScrollSpeed());
    SmoothScrollMotionTest();
    utassert(EngineMupdf_UnitTestEbookLineSpacingCss());
    utassert(EngineMupdf_UnitTestFormatUnixTime());
    utassert(EngineMupdf_UnitTestEbookFontFamilyCss());
    utassert(EngineMupdf_UnitTestEbookMarginCss());
    utassert(EngineMupdf_UnitTestMergeEBookUI());
    utassert(EngineMupdf_UnitTestHtmlDrawAbort());
    utassert(EngineMupdf_UnitTestPageLabels());
    utassert(EngineBase_UnitTestTextOutlivesInvalidate());
    utassert(EngineMupdf_UnitTestDoi());
    utassert(Accelerators_UnitTestFolderNavIsSafe());
    utassert(Accelerators_UnitTestTreeTakesLetters());
    utassert(Accelerators_UnitTestCreateAnnotEdit());
    utassert(Accelerators_UnitTestCustomShortcutShown());
    utassert(AnnotSearch_UnitTests());
    utassert(RenderCache_UnitTestCookieUnlocked());
    utassert(RenderCache_UnitTestPredictiveRows());
    utassert(RenderCache_UnitTestBitmapBudget());
    utassert(RenderCache_UnitTestFullOfOneVisiblePage());
    utassert(RenderCache_UnitTestFullOfOldZoom());
    utassert(RenderCache_UnitTestReduceTileSize());
    utassert(DisplayModel_UnitTestZoomFallback());
    utassert(EngineEbook_UnitTestUrlLink());
    utassert(DisplayModel_UnitTestFreePanFirstPage());
    utassert(DocController_UnitTestDestroyHook());
    utassert(AdvancedSettings_UnitTestPolicyEdits());
    utassert(Commands_UnitTestIdLimit());
    ReadAloudHighlight_UnitTests();
#endif
    CrashHandler_UnitTests();
    return utassert_print_results();
}

#endif
