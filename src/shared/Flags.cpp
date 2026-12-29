/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/File.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "Settings.h"
#include "DisplayMode.h"
// ng: Print.h needs the win32 printing types (step 14); this is all we use
void GetPrintersInfo(str::Builder& out);
#if OS_WIN
#include "Translations.h"
#endif
#include "Flags.h"
#include "SumatraLog.h"

// where -x unpacks without -d
constexpr char kExtractDirName[] = "sumatra-files";

// @gen-start flags
// clang-format off
enum class Arg {
    Unknown = -1,
    Silent = 0, Silent2 = 1, FastInstall = 2, PrintToDefault = 3,
    PrintDialog = 4, PrintDialogAdobe = 5, Help = 6, Help2 = 7,
    Help3 = 8, ExitWhenDone = 9, ExitOnPrint = 10, Restrict = 11,
    Presentation = 12, FullScreen = 13, InvertColors = 14, InvertColors2 = 15,
    Console = 16, Install = 17, UnInstall = 18, WithFilter = 19,
    WithSearch = 20, WithPreview = 21, Rand = 22, Extract = 23,
    TestPlugin = 24, NewWindow = 25, Log = 26, LogToFile = 27,
    CrashOnOpen = 28, ReuseInstance = 29, EscToExit = 30, ArgEnumPrinters = 31,
    ListPrinters = 32, SleepMs = 33, PrintTo = 34, PrintSilent = 35,
    PrintSettings = 36, InverseSearch = 37, ForwardSearch1 = 38, ForwardSearch2 = 39,
    NamedDest = 40, NamedDest2 = 41, Page = 42, View = 43,
    Zoom = 44, Scroll = 45, AppData = 46, Plugin = 47,
    StressTest = 48, N = 49, Max = 50, MaxFiles = 51,
    Render = 52, ExtractText = 53, Bench = 54, Dir = 55,
    InstallDir = 56, Lang = 57, UpdateSelfTo = 58, ArgDeleteFile = 59,
    BgCol = 60, BgCol2 = 61, FwdSearchOffset = 62, FwdSearchWidth = 63,
    FwdSearchColor = 64, FwdSearchPermanent = 65, MangaMode = 66, Search = 67,
    AllUsers = 68, AllUsers2 = 69, RunInstallNow = 70, Adobe = 71,
    DDE = 72, Pwd = 73, SetColorRange = 74, UpgradeFrom = 75,
    ForTesting = 76, QuickLook = 77, QuickLookAgent = 78, WindowPos = 79,
    DumpExif = 80, DumpChm = 81, Control = 82, UnitTests = 83,
    ForAi = 84, NewWindowTabs = 85, HtmlBackend = 86, NoDesktopShortcut = 87,
    StartPerfLog = 88, LogPerfFile = 89, ConfigureRestrictedUse = 90, WithThumbnails = 91,
    SendMeAFileUrl = 92, SendMeAFileApiKey = 93, InstallFromPortable = 94, ApplyShellOptions = 95,
    CrashFiles = 96, Mcp = 97, McpLong = 98,
};

static SeqStrings gArgNames =
    "s\0" "silent\0" "fast-install\0" "print-to-default\0"
    "print-dialog\0" "p\0" "h\0" "?\0"
    "help\0" "exit-when-done\0" "exit-on-print\0" "restrict\0"
    "presentation\0" "fullscreen\0" "invertcolors\0" "invert-colors\0"
    "console\0" "install\0" "uninstall\0" "with-filter\0"
    "with-search\0" "with-preview\0" "rand\0" "x\0"
    "test-plugin\0" "new-window\0" "log\0" "log-to-file\0"
    "crash-on-open\0" "reuse-instance\0" "esc-to-exit\0" "enum-printers\0"
    "list-printers\0" "sleep-ms\0" "print-to\0" "t\0"
    "print-settings\0" "inverse-search\0" "forward-search\0" "fwdsearch\0"
    "nameddest\0" "named-dest\0" "page\0" "view\0"
    "zoom\0" "scroll\0" "appdata\0" "plugin\0"
    "stress-test\0" "n\0" "max\0" "max-files\0"
    "render\0" "extract-text\0" "bench\0" "d\0"
    "install-dir\0" "lang\0" "update-self-to\0" "delete-file\0"
    "bgcolor\0" "bg-color\0" "fwdsearch-offset\0" "fwdsearch-width\0"
    "fwdsearch-color\0" "fwdsearch-permanent\0" "manga-mode\0" "search\0"
    "all-users\0" "allusers\0" "run-install-now\0" "a\0"
    "dde\0" "pwd\0" "set-color-range\0" "upgrade-from\0"
    "for-testing\0" "quicklook\0" "quicklook-agent\0" "window-pos\0"
    "dump-exif\0" "dump-chm\0" "dbg-control\0" "unit-tests\0"
    "for-ai\0" "new-window-tabs\0" "html-backend\0" "no-desktop-shortcut\0"
    "start-perf-log\0" "log-perf-file\0" "configure-restricted-use\0" "with-thumbnails\0"
    "sendmeafile-url\0" "sendmeafile-api-key\0" "install-from-portable\0" "apply-shell-options\0"
    "crash-files\0" "mcp\0" "-mcp\0";
// clang-format on
// @gen-end flags

#if OS_WIN
// consoleOnly: skip the GUI text dialog (CLI -list-printers with -console/-silent)
void ShowPrintersDialog(bool consoleOnly) {
    str::Builder out;

    gLogToConsole = true;
    RedirectIOToExistingConsole();

    GetPrintersInfo(out);
    log(ToStr(out));

    gLogToConsole = false;
    // CLI (-list-printers with -console/-silent, or stdout already a console):
    // print only. Otherwise show the text dialog (e.g. CmdListPrinters).
    if (!consoleOnly) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (hOut && hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &mode)) {
            consoleOnly = true;
        }
    }
    if (!consoleOnly) {
        ShowTextInWindowDialog(TrN("SumatraPDF - Show Printers"), ToStr(out));
    }
}
#else
static TempStr GetDefaultPrinterNameTemp() {
    return str::DupTemp(StrL("\037default-printer"));
}

static TempStr ResolveLnkTemp(Str path) {
    return str::DupTemp(path);
}

// consoleOnly: POSIX command-line builds always print this report to stdout
void ShowPrintersDialog(bool) {
    str::Builder out;
    GetPrintersInfo(out);
    gLogToConsole = true;
    log(ToStr(out));
    gLogToConsole = false;
}
#endif

// parses a list of page ranges such as 1,3-5,7- (i..e all but pages 2 and 6)
// into an interable list (returns nullptr on parsing errors)
// caller must delete the result
bool ParsePageRanges(Str ranges, Vec<PageRange>& result) {
    if (len(ranges) == 0) {
        return false;
    }

    StrVec rangeList;
    Split(&rangeList, ranges, StrL(","), true);
    SortNatural(&rangeList);

    for (Str rangeStr : rangeList) {
        int start, end;
        if (!str::IsNull(str::Parse(rangeStr, "%d-%d%$", &start, &end)) && 0 < start && start <= end) {
            VecAppend(result, PageRange{start, end});
        } else if (!str::IsNull(str::Parse(rangeStr, "%d-%$", &start)) && 0 < start) {
            VecAppend(result, PageRange{start, INT_MAX});
        } else if (!str::IsNull(str::Parse(rangeStr, "%d%$", &start)) && 0 < start) {
            VecAppend(result, PageRange{start, start});
        } else {
            return false;
        }
    }

    return len(result) > 0;
}

// a valid page range is a non-empty, comma separated list of either
// single page ("3") numbers, closed intervals "2-4" or intervals
// unlimited to the right ("5-")
bool IsValidPageRange(Str ranges) {
    Vec<PageRange> rangeList;
    return ParsePageRanges(ranges, rangeList);
}

// <s> can be:
// * "loadonly"
// * description of page ranges e.g. "1", "1-5", "2-3,6,8-10"
bool IsBenchPagesInfo(Str s) {
    return str::EqI(s, StrL("loadonly")) || IsValidPageRange(s);
}

// -view [continuous][singlepage|facing|bookview]
static void ParseViewMode(DisplayMode* mode, Str s) {
    *mode = DisplayModeFromString(s, DisplayMode::Automatic);
}

static SeqStrings zoomValues =
    "fit page\0fitpage\0fit-page\0"
    "fit width\0fitwidth\0fit-width\0"
    "fit height\0fitheight\0fit-height\0"
    "fit content\0fitcontent\0fit-content\0"
    "fit visible\0fitvisible\0fit-visible\0";

// -zoom [fitwidth|fitheight|fitpage|fitcontent|fitvisible|n]
// if a number, it's in percent e.g. 12.5 means 12.5%
// 100 means 100% i.e. actual size as e.g. given in PDF file
static void ParseZoomValue(float* zoom, Str txtOrig) {
    TempStr txtDup = str::DupTemp(txtOrig);
    str::ToLowerInPlace(txtDup);
    int zoomVal = SeqStrIndex(zoomValues, txtDup);
    if (zoomVal >= 0) {
        // 0-2 : fit page
        // 3-5 : fit width
        // 6-8 : fit height
        // 9-11: fit content
        // 12-14: fit visible
        *zoom = kZoomFitVisible;
        if (zoomVal <= 11) {
            *zoom = kZoomFitContent;
        }
        if (zoomVal <= 8) {
            *zoom = kZoomFitHeight;
        }
        if (zoomVal <= 5) {
            *zoom = kZoomFitWidth;
        }
        if (zoomVal <= 2) {
            *zoom = kZoomFitPage;
        }
        return;
    }
    // remove trailing % in place, if exists
    if (str::EndsWith(txtDup, StrL("%"))) {
        txtDup.len--;
    }
    str::Parse(txtDup, "%f", zoom);
    // prevent really small zoom and zoom values that are not valid numbers
    // (which would be parsed as 0)
    if (*zoom < 1.f) {
        *zoom = kZoomActualSize;
    }
}

// -window-pos <width>x<height>@<x>x<y> e.g. 960x540@960x0
static void ParseWindowPos(Rect* rect, Str txt) {
    int dx, dy, x, y;
    if (str::IsNull(str::Parse(txt, "%dx%d@%dx%d%$", &dx, &dy, &x, &y))) {
        return;
    }
    if (dx <= 0 || dy <= 0) {
        return;
    }
    *rect = Rect(x, y, dx, dy);
}

// -scroll x,y
static void ParseScrollValue(Point* scroll, Str txt) {
    int x, y;
    if (!str::IsNull(str::Parse(txt, "%d,%d%$", &x, &y))) {
        *scroll = Point(x, y);
    }
}

// Adobe Reader /t accepts optional driver and port after the printer name; we ignore them.
static Str AdditionalParam(StrNode* next) {
    if (!next || CouldBeArg(next->s)) {
        return {};
    }
    return next->s;
}

static Str EatParam(StrNode*& next) {
    if (!next) {
        return {};
    }
    Str s = next->s;
    next = next->next;
    return s;
}

static void SkipOptionalAdobePrinterParams(StrNode*& next) {
    Str driver = AdditionalParam(next);
    if (len(driver) == 0 || CouldBeArg(driver)) {
        return;
    }
    EatParam(next);
    Str port = AdditionalParam(next);
    if (len(port) == 0 || CouldBeArg(port)) {
        return;
    }
    EatParam(next);
}

static Arg GetArg(Str s) {
    if (!CouldBeArg(s)) {
        return Arg::Unknown;
    }
    Str arg(s.s + 1, s.len - 1);
    int idx = SeqStrIndexIS(gArgNames, arg);
    if (idx < 0) {
        return Arg::Unknown;
    }
    return (Arg)idx;
}

// https://stackoverflow.com/questions/619158/adobe-reader-command-line-reference
// https://www.robvanderwoude.com/commandlineswitches.php#Acrobat
// with Sumatra extensions
static void ParseAdobeFlags(FileArgs& i, Str s) {
    StrVec parts;
    StrVec parts2;
    Str name;
    Str val;
    int valN;

    // tha args can be separated with `#` or `?` or `:`
    // i.e. `foo#bar` or foo&bar` or `foo:bar`
    Split(&parts, s, StrL("&"), true);
    if (len(parts) == 1) {
        parts.Reset();
        Split(&parts, s, StrL("#"), true);
    }
    if (len(parts) == 1) {
        parts.Reset();
        Split(&parts, s, StrL(";"), true);
    }

    for (Str part : parts) {
        parts2.Reset();
        Split(&parts2, part, StrL("="), true);
        if (len(parts2) != 2) {
            continue;
        }
        name = parts2[0];
        val = parts2[1];
        valN = ParseInt(val);

        // https://pdfobject.com/pdf/pdf_open_parameters_acro8.pdf
        if (str::EqI(name, StrL("nameddest"))) {
            i.destName = str::Dup(val);
            continue;
        }
        if (str::EqI(name, StrL("page")) && valN >= 1) {
            i.pageNumber = valN;
            continue;
        }
        // comment=
        // collab=setting
        if (str::EqI(name, StrL("zoom"))) {
            // TODO: handle zoom
            // 100 is 100%
            continue;
        }
        if (str::EqI(name, StrL("view"))) {
            // TODO: Fit FitH FitH,top FitV FitV,left
            // FitB FitBH FitBH,top FitBV, FitBV,left
            continue;
        }
        // viewrect
        // pagemode=bookmarks, thumbs, none
        // scrollbar=1|0
        if (str::EqI(name, StrL("search"))) {
            if (len(val) > 0) {
                i.search = str::Dup(val);
            }
            continue;
        }
        // toolbar=1|0
        // statusbar=1|0
        // messages=1|0
        // navpanes=1|0
        // highlight=lrt,rt,top,btm
        // fdf=URL

        // those are Sumatra additions

        if (str::EqI(name, StrL("annotatt")) && valN > 0) {
            // for annotations that are attachments this is pdf object number
            // representing the attachment
            i.annotAttObjNum = valN;
            continue;
        }

        if (str::EqI(name, StrL("attachno")) && valN > 0) {
            // this is attachment number, use PdfLoadAttachment() to load it
            i.attachmentNo = valN;
            continue;
        }
    }
}

FileArgs::~FileArgs() {
    str::Free(origPath);
    str::Free(cleanPath);
    str::Free(destName);
    str::Free(search);
}

// given file path `foo.pdf?page=4;dest=foo` etc., extract `?page=4;dest=foo`
// args into FileArgs
// returns nullptr if there are not args
FileArgs* ParseFileArgs(Str path) {
    Str before, after;
    if (!str::CutCharLast(path, '?', &before, &after)) {
        return nullptr;
    }
    // don't mutilate long paths starting with "\\?\" or a garbled drive path
    if (before.len == 2 || before.len == 0) {
        return nullptr;
    }
    FileArgs* res = new FileArgs();
    res->origPath = str::Dup(path);
    res->cleanPath = str::Dup(before);
    ParseAdobeFlags(*res, after);
    return res;
}

// Spaces separate tokens ("1, 3, odd"). Spaces inside a token stay
// ("bin=Tray 1", "docname=Test Job").
static void TrimPrintSettingSpaces(Str& s) {
    if (!s.s || len(s) == 0) {
        return;
    }
    int dst = 0;
    int i = 0;
    while (i < len(s)) {
        while (i < len(s) && s.s[i] == ' ') {
            i++;
        }
        int start = dst;
        while (i < len(s) && s.s[i] != ',') {
            s.s[dst++] = s.s[i++];
        }
        while (dst > start && s.s[dst - 1] == ' ') {
            dst--;
        }
        if (i < len(s) && s.s[i] == ',') {
            s.s[dst++] = s.s[i++];
        }
    }
    s.s[dst] = 0;
    s.len = dst;
}

/* parse argument list. we assume that all unrecognized arguments are file names. */
// ng: the body is portable; only turning the platform's command line into an
// argument list differs (ParseFlags on Windows, ParseFlagsArgv off it)
static void ParseFlagNodes(Arena* a, StrNode* firstArg, Flags& i, Str toolNames) {
    ReportIf(!a);

    // if the first argument is a tool name, skip parsing flags entirely
    if (toolNames && firstArg) {
        if (SeqStrIndexIS(toolNames.s, firstArg->s) >= 0) {
            return;
        }
    }

    Str param = {};
    int paramInt = 0;

    StrNode* nextArg = firstArg;
    for (StrNode* argNode = firstArg; argNode; argNode = nextArg) {
        Str argName = argNode->s;
        nextArg = argNode->next;
        // we register SumatraPDF with "%1" "%2" "%3" "%4"
        // for some reason that makes Directory Opus "Open With" provide the file twice
        // and gives "%3" and "%4' on cmd-line.
        // this is a hack to ignore that
        if (str::Eq(argName, StrL("%2")) || str::Eq(argName, StrL("%3")) || str::Eq(argName, StrL("%4"))) {
            logf("ParseFlags: skipping '%s'\n", argName);
            continue;
        }
        Arg arg = GetArg(argName);
        if (arg == Arg::Unknown) {
            goto CollectFile;
        }
        logf("ParseFlags: argName: '%s', arg: %d\n", argName, (int)arg);

        if (arg == Arg::Silent || arg == Arg::Silent2) {
            // silences errors happening during -print-to and -print-to-default
            i.silent = true;
            continue;
        }
        if (arg == Arg::PrintToDefault) {
            i.printerName = str::Dup(a, GetDefaultPrinterNameTemp());
            if (len(i.printerName) == 0) {
                i.printDialog = true;
            }
            i.exitWhenDone = true;
            continue;
        }
        if (arg == Arg::PrintDialog || arg == Arg::PrintDialogAdobe) {
            i.printDialog = true;
            continue;
        }
        if (arg == Arg::PrintSilent) {
            // Adobe Reader: /t <file> <printer> [<driver> [<port>]]
            // also: <file> /t <printer> when the file is given earlier on the cmd-line
            Str p1 = EatParam(nextArg);
            if (len(p1) == 0) {
                goto CollectFile;
            }
            Str p2 = AdditionalParam(nextArg);
            if (p2 && !CouldBeArg(p2)) {
                if (len(i.fileNames) == 0 || !str::Eq(i.fileNames[len(i.fileNames) - 1], p1)) {
                    i.fileNames.Append(p1);
                }
                i.printerName = str::Dup(a, EatParam(nextArg));
            } else if (len(i.fileNames) > 0) {
                i.printerName = str::Dup(a, p1);
            } else {
                i.fileNames.Append(p1);
                i.printerName = str::Dup(a, GetDefaultPrinterNameTemp());
                if (len(i.printerName) == 0) {
                    i.printDialog = true;
                }
            }
            i.exitWhenDone = true;
            SkipOptionalAdobePrinterParams(nextArg);
            continue;
        }
        if (arg == Arg::Help || arg == Arg::Help2 || arg == Arg::Help3) {
            i.showHelp = true;
            continue;
        }
        if (arg == Arg::ExitWhenDone || arg == Arg::ExitOnPrint) {
            // only affects -print-dialog (-print-to and -print-to-default
            // always exit on print) and -stress-test (useful for profiling)
            i.exitWhenDone = true;
            continue;
        }
        if (arg == Arg::Restrict) {
            i.restrictedUse = true;
            continue;
        }
        if (arg == Arg::Presentation) {
            i.enterPresentation = true;
            continue;
        }
        if (arg == Arg::FullScreen) {
            i.enterFullScreen = true;
            continue;
        }
        if (arg == Arg::InvertColors || arg == Arg::InvertColors2) {
            // -invertcolors is for backwards compat (was used pre-1.3)
            // -invert-colors is for consistency; maps to DocumentColorsFollowTheme = smart
            i.invertColors = true;
            continue;
        }
        if (arg == Arg::Console) {
            i.showConsole = true;
            continue;
        }
        if (arg == Arg::NoDesktopShortcut) {
            i.noDesktopShortcut = true;
            continue;
        }
        if (arg == Arg::StartPerfLog) {
            i.startPerfLog = true;
            continue;
        }
        if (arg == Arg::Install) {
            i.install = true;
            continue;
        }
        if (arg == Arg::InstallFromPortable) {
            i.installFromPortable = true;
            i.install = true;
            continue;
        }
        if (arg == Arg::FastInstall) {
            i.fastInstall = true;
            continue;
        }
        if (arg == Arg::UnInstall) {
            i.uninstall = true;
            continue;
        }
        if (arg == Arg::WithFilter || arg == Arg::WithSearch) {
            i.withFilter = true;
            continue;
        }
        if (arg == Arg::WithPreview) {
            i.withPreview = true;
            continue;
        }
        if (arg == Arg::WithThumbnails) {
            i.withThumbnails = true;
            continue;
        }
        if (arg == Arg::Rand) {
            i.stressRandomizeFiles = true;
            continue;
        }
        if (arg == Arg::Extract) {
            i.justExtractFiles = true;
            continue;
        }
        if (arg == Arg::TestPlugin) {
            i.testPlugin = true;
            // remaining args are for the plugin test
            break;
        }
        if (arg == Arg::NewWindow) {
            i.inNewWindow = true;
            continue;
        }
        if (arg == Arg::NewWindowTabs) {
            i.inNewWindowTabs = true;
            continue;
        }
        if (arg == Arg::Mcp || arg == Arg::McpLong) {
            i.mcp = true;
            continue;
        }
        if (arg == Arg::ForTesting) {
            i.forTesting = true;
            continue;
        }
        if (arg == Arg::SendMeAFileUrl || arg == Arg::SendMeAFileApiKey) {
            if (AdditionalParam(nextArg)) {
                Str& value = arg == Arg::SendMeAFileUrl ? i.sendMeAFileUrl : i.sendMeAFileApiKey;
                value = str::Dup(a, EatParam(nextArg));
            }
            continue;
        }
        if (arg == Arg::QuickLook) {
            i.quickLook = true;
            continue;
        }
        if (arg == Arg::QuickLookAgent) {
            i.quickLookAgent = true;
            continue;
        }
        if (arg == Arg::UnitTests) {
            i.unitTests = true;
            i.exitImmediately = true;
            continue;
        }
        if (arg == Arg::ConfigureRestrictedUse) {
            i.configureRestrictedUse = true;
            continue;
        }
        if (arg == Arg::ForAi) {
            i.forAi = true;
            continue;
        }
        if (arg == Arg::Log) {
            i.log = true;
            continue;
        }
        if (arg == Arg::RunInstallNow) {
            i.runInstallNow = true;
            continue;
        }
        if ((arg == Arg::AllUsers) || (arg == Arg::AllUsers2)) {
            i.allUsers = true;
            continue;
        }
        if (arg == Arg::CrashOnOpen) {
            // to make testing of crash reporting system in pre-release/release
            // builds possible
            i.crashOnOpen = true;
            continue;
        }
        if (arg == Arg::ReuseInstance) {
            // for backwards compatibility, -reuse-instance reuses whatever
            // instance has registered as DDE server
            i.reuseDdeInstance = true;
            continue;
        }
        if (arg == Arg::EscToExit) {
            i.globalPrefArgs.Append(argName);
            continue;
        }
        if ((arg == Arg::ArgEnumPrinters) || (arg == Arg::ListPrinters)) {
            // defer UI until after SetCurrentLang() so Tr resolves (issue #5697).
            // Do not return early: later flags like -console / -silent must still apply.
            i.showPrintersDialog = true;
            i.exitImmediately = true;
            continue;
        }
        param = EatParam(nextArg);
        // following args require at least one param
        // if no params here, assume this is a file
        if (len(param) == 0) {
            // argName starts with '-' but there are no params after that and it's not
            // one of the args without params, so assume this is a file that starts with '-'
            goto CollectFile;
        }
        paramInt = ParseInt(param);

        if (arg == Arg::LogToFile) {
            i.logFile = str::Dup(a, param);
            i.log = true;
            continue;
        }

        if (arg == Arg::ApplyShellOptions || arg == Arg::CrashFiles) {
            Str& value = arg == Arg::CrashFiles ? i.crashFiles : i.applyShellOptions;
            value = str::Dup(a, param);
            continue;
        }

        if (arg == Arg::SleepMs) {
            i.sleepMs = paramInt;
            continue;
        }

        if (arg == Arg::PrintTo) {
            i.printerName = str::Dup(a, param);
            i.exitWhenDone = true;
            continue;
        }
        if (arg == Arg::PrintSettings) {
            // argument is a comma separated list of page ranges and
            // advanced options [even|odd|last], [noscale|shrink|fit] and [autorotation|portrait|landscape] and
            // disable-auto-rotation; page numbers can be negative (-1 = last page)
            // e.g. -print-settings "1-3,5,10-8,odd,fit" or "last" or "-1"
            i.printSettings = str::Dup(a, param);
            str::TransCharsInPlace(i.printSettings, StrL(";"), StrL(","));
            TrimPrintSettingSpaces(i.printSettings);
            continue;
        }
        if (arg == Arg::InverseSearch) {
            i.inverseSearchCmdLine = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Control) {
            i.controlPipeName = str::Dup(a, param);
            continue;
        }
        if ((arg == Arg::ForwardSearch1 || arg == Arg::ForwardSearch2) && AdditionalParam(nextArg)) {
            // -forward-search is for consistency with -inverse-search
            // -fwdsearch is for consistency with -fwdsearch-*
            i.forwardSearchOrigin = str::Dup(a, param);
            i.forwardSearchLine = ParseInt(EatParam(nextArg));
            continue;
        }
        if (arg == Arg::NamedDest || arg == Arg::NamedDest2) {
            // -nameddest is for backwards compat (was used pre-1.3)
            // -named-dest is for consistency
            i.namedDest = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Page) {
            i.pageNumber = paramInt;
            continue;
        }
        if (arg == Arg::View) {
            ParseViewMode(&i.startView, param);
            continue;
        }
        if (arg == Arg::Zoom) {
            ParseZoomValue(&i.startZoom, param);
            continue;
        }
        if (arg == Arg::Scroll) {
            ParseScrollValue(&i.startScroll, param);
            continue;
        }
        if (arg == Arg::WindowPos) {
            ParseWindowPos(&i.windowPos, param);
            continue;
        }
        if (arg == Arg::HtmlBackend) {
            i.htmlBackend = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::LogPerfFile) {
            i.perfLogFile = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::AppData) {
            i.appdataDir = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Plugin) {
            // -plugin [<URL>] <parent HWND>
            // <parent HWND> is a (numeric) window handle to
            // become the parent of a frameless SumatraPDF
            // (used e.g. for embedding it into a browser plugin)
            if (AdditionalParam(nextArg) && !str::IsDigit(param.s[0])) {
                i.pluginURL = str::Dup(a, param);
                i.hwndPluginParent = (HWND)(intptr_t)ParseInt64(EatParam(nextArg));
            } else {
                i.hwndPluginParent = (HWND)(intptr_t)ParseInt64(param);
            }
            continue;
        }

        if (arg == Arg::StressTest) {
            // -stress-test <file or dir path> [<file filter>] [<page/file range(s)>] [<cycle
            // count>x]
            // e.g. -stress-test file.pdf 25x    for rendering file.pdf 25 times
            //      -stress-test file.pdf 1-3  render only pages 1, 2 and 3 of file.pdf
            //      -stress-test dir 301-  2x  render all files in dir twice, skipping first 300
            //      -stress-test dir *.pdf;*.xps  render all files in dir that are either PDF or XPS
            i.stressTestPath = str::Dup(a, param);
            Str s = AdditionalParam(nextArg);
            if (str::ContainsChar(s, '*')) {
                i.stressTestFilter = str::Dup(a, EatParam(nextArg));
                s = AdditionalParam(nextArg);
            }
            if (s && IsValidPageRange(s)) {
                i.stressTestRanges = str::Dup(a, EatParam(nextArg));
                s = AdditionalParam(nextArg);
            }
            int num;
            if (s && !str::IsNull(str::Parse(s, "%dx%$", &num)) && num > 0) {
                i.stressTestCycles = num;
                EatParam(nextArg);
            }
            continue;
        }

        if (arg == Arg::N) {
            i.stressParallelCount = paramInt;
            continue;
        }
        if (arg == Arg::Max) {
            i.stressTestMax = paramInt;
            continue;
        }
        if (arg == Arg::MaxFiles) {
            i.maxFiles = paramInt;
            continue;
        }
        if (arg == Arg::Render) {
            i.testRenderPage = true;
            i.pageNumber = paramInt;
            continue;
        }
        if (arg == Arg::ExtractText) {
            i.testExtractPage = true;
            i.pageNumber = paramInt;
            continue;
        }
        if (arg == Arg::Bench) {
            i.pathsToBenchmark.Append(param);
            Str s = AdditionalParam(nextArg);
            if (s && IsBenchPagesInfo(s)) {
                s = EatParam(nextArg);
                i.pathsToBenchmark.Append(s);
            } else {
                // pathsToBenchmark are always in pairs
                // i.e. path + page spec
                // if page spec is missing, we do empty Str
                i.pathsToBenchmark.Append({});
            }
            i.exitImmediately = true;
            continue;
        }
        if (arg == Arg::Dir || arg == Arg::InstallDir) {
            i.installDir = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::DDE) {
            i.dde = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Pwd) {
            i.password = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::DumpExif) {
            i.fileNames.Append(str::Dup(a, param));
            i.dumpExif = true;
            i.exitImmediately = true;
            continue;
        }
        if (arg == Arg::DumpChm) {
            i.fileNames.Append(str::Dup(a, param));
            i.dumpChm = true;
            i.exitImmediately = true;
            continue;
        }
        if (arg == Arg::Lang) {
            // deprecated: prefer the UiLanguage setting
            i.lang = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::UpdateSelfTo) {
            i.updateSelfTo = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::UpgradeFrom) {
            i.upgradeFrom = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::ArgDeleteFile) {
            i.deleteFile = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Search) {
            i.search = str::Dup(a, param);
            continue;
        }
        if (arg == Arg::Adobe) {
            FileArgs fargs;
            ParseAdobeFlags(fargs, param);
            i.search = fargs.search ? str::Dup(a, fargs.search) : i.search;
            i.namedDest = fargs.destName ? str::Dup(a, fargs.destName) : i.namedDest;
            i.pageNumber = fargs.pageNumber > 0 ? fargs.pageNumber : i.pageNumber;
            // TODO: annotAttObjNum and attachmentNo?
            continue;
        }
        if (arg == Arg::BgCol || arg == Arg::BgCol2 || arg == Arg::FwdSearchOffset || arg == Arg::FwdSearchWidth ||
            arg == Arg::FwdSearchColor || arg == Arg::FwdSearchPermanent || arg == Arg::MangaMode) {
            i.globalPrefArgs.Append(argName);
            i.globalPrefArgs.Append(param);
            continue;
        }
        if (arg == Arg::SetColorRange && AdditionalParam(nextArg)) {
            i.globalPrefArgs.Append(argName);
            i.globalPrefArgs.Append(param);
            i.globalPrefArgs.Append(EatParam(nextArg));
            continue;
        }
        // again, argName is any of the known args, so assume it's a file starting with '-'
        nextArg = argNode->next;

    CollectFile:
        // Resolve shell shortcuts so opening a .lnk loads the target document.
        Str filePath = argName;
        if (str::EndsWithI(filePath, StrL(".lnk"))) {
            filePath = ResolveLnkTemp(argName);
        }
        if (filePath) { // resolve might fail
            i.fileNames.Append(filePath);
        }
    }

    if (i.justExtractFiles) {
        // silently extract files to the -d directory, else to sumatra-files
        // under the current directory ("-d ." unpacks next to this exe)
        i.silent = true;
        if (len(i.installDir) == 0) {
            // absolute: SHCreateDirectoryEx refuses a relative path
            i.installDir = str::Dup(a, path::NormalizeTemp(StrL(kExtractDirName)));
        }
    }
}

#if OS_WIN
void ParseFlags(Arena* a, WStr cmdLine, Flags& i, Str toolNames) {
    StrNode* root = ParseCmdLine(cmdLine);
    defer {
        FreeStrNode(nullptr, root);
    };
    // skip argv[0], the executable
    ParseFlagNodes(a, root ? root->next : nullptr, i, toolNames);
}
#endif

// ng: off Windows the platform already split the command line for us
void ParseFlagsArgv(Arena* a, int argc, char** argv, Flags& i, Str toolNames) {
    StrNode* root = nullptr;
    StrNode* tail = nullptr;
    for (int n = 1; n < argc; n++) {
        Str arg = Str(argv[n]);
        if (len(arg) == 0) {
            continue;
        }
        StrNode* node = AllocStrNode(nullptr, arg);
        if (!root) {
            root = node;
        } else {
            tail->next = node;
        }
        tail = node;
    }
    defer {
        FreeStrNode(nullptr, root);
    };
    ParseFlagNodes(a, root, i, toolNames);
}

// The DDE commands that open fullPath in a running instance the way this
// command line would open it here. newWindow 2 forces a new window.
TempStr OpenDdeCmdTemp(Str fullPath, const Flags& i, bool isFirstWin, u32 newWindow) {
    str::Builder cmd;
    cmd.Append(fmt("[Open(\"%s\", %d, 1, 0)]", fullPath, newWindow));
    if (i.namedDest && isFirstWin) {
        cmd.Append(fmt("[GotoNamedDest(\"%s\", \"%s\")]", fullPath, i.namedDest));
    } else if (i.pageNumber > 0 && isFirstWin) {
        cmd.Append(fmt("[GotoPage(\"%s\", %d)]", fullPath, i.pageNumber));
    }
    if ((i.startView != DisplayMode::Automatic || i.startZoom != kInvalidZoom ||
         i.startScroll.x != -1 && i.startScroll.y != -1) &&
        isFirstWin) {
        Str viewModeStr = DisplayModeToString(i.startView);
        cmd.Append(fmt("[SetView(\"%s\", \"%s\", %.2f, %d, %d)]", fullPath, viewModeStr, i.startZoom, i.startScroll.x,
                       i.startScroll.y));
    }
    if (i.forwardSearchOrigin && i.forwardSearchLine) {
        TempStr srcPath = path::NormalizeTemp(i.forwardSearchOrigin);
        cmd.Append(fmt("[ForwardSearch(\"%s\", \"%s\", %d, 0, 0, 1)]", fullPath, srcPath, i.forwardSearchLine));
    }
    if (i.search) {
        // HandleSearchCmd unescapes "" to "
        TempStr term = str::ReplaceTemp(i.search, StrL("\""), StrL("\"\""));
        cmd.Append(fmt("[Search(\"%s\",\"%s\")]", fullPath, term));
    }
    if ((i.enterPresentation || i.enterFullScreen) && isFirstWin) {
        Str name = i.enterPresentation ? StrL("Presentation") : StrL("FullScreen");
        cmd.Append(fmt("[%s(\"%s\")]", name, fullPath));
    }
    return ToStrTemp(cmd);
}
