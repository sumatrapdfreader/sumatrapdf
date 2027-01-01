/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// `-dbg-control <pipe>`: the automation channel orig drives its scripted tests
// with. The wire protocol (length-prefixed packets of typed arguments over a
// named pipe), the command numbering and the request loop are orig's, so the
// same client talks to both.
//
// ng: orig answers 100 commands, most of them through helpers in
// SumatraTest.cpp / the win32 layout probes, neither of which this port has
// (the matrix drops SumatraTest.cpp). Ported here are the commands whose
// answer this port can give - which is what finally calls the `*ResultTemp`
// hooks earlier steps added and left without a caller. The numbering is orig's
// so the rest can be filled in later; an unimplemented one answers
// "NOTPORTED <n>" instead of silently doing nothing.

#include "gui/GpuiBridge.h"
#include "base/Pixmap.h"
#include "base/UITask.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#if OS_WIN
#include "base/Win.h"
#elif !OS_WASM
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <errno.h>
#endif
#include "base/CrashHandler.h"

#include "gui/UIModels.h"
#include "ProgressUpdateUI.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"
#include "DocController.h"
#include "MarkdownModel.h"
#include "gui/BrowserView.h"
#include "DocProperties.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "Commands.h"
#include "CommandPalette.h"
#include "CommandAvailability.h"
#include "Menu.h"
#include "ContentHash.h"
#include "ServerFiles.h"
#include "AppSettings.h"
#include "Flags.h"
#if OS_WIN
#include "Installer.h"
#include "InstallerUtil.h"
#endif
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "ImageReplace.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "HomePage.h"
#include "TextSelection.h"
#include "Selection.h"
#include "SelectionHandlers.h"
#include "TextSearch.h"
#include "FileHistory.h"
#include "Favorites.h"
#include "PagePosition.h"
#include "SelectionTranslate.h"
#include "SearchAndDDE.h"
#include "SumatraTest.h"
#include "PdfSync.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "Notifications.h"
#include "AIChatCommon.h"
#include "EutlTrust.h"
#include "PdfTools.h"
#include "Tabs.h"
#include "Toolbar.h"
#include "gui/AppShell.h"
#include "gui/ToolWindow.h"
#include "gui/NativeFileDlg.h"
#include "gui/DocCanvas.h"
#include "gui/TabsUI.h"
#include "gui/Sidebar.h"
#include "SignatureUI.h"
#if OS_WIN
#include "gui/Dpi.h"
#include "gui/PlatformFont.h"
#endif
#include "SumatraDialogs.h"
#include "SumatraConfig.h"
#include "IssueReport.h"
#include "PageGridDialogCommon.h"
#include "DocumentProperties.h"
#include "NavFilesInFolder.h"
#include "EngineAll.h"
#include "PdfCad.h"
#include "base/ByteReaderWriter.h"
#include "PdfCreator.h"
#include "ImageSaveCropResize.h"
#include "ImageReader.h"
#include "Annotation.h"
#include "AnnotEditToolbar.h"
#include "AnnotEditToolbarCommon.h"
#include "AnnotPlacement.h"
#include "AnnotFilterToolbar.h"
#include "SelectionToolbar.h"
#include "RefHover.h"
#include "PerfLog.h"
#include "AnnotTextPopup.h"
#include "MeasurementToolbar.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "OverlayScrollbar.h"
#include "SumatraControl.h"
#include "SumatraControlCommon.h"
#include "StripGroups.h"
#include "BrightnessContrastDialogCommon.h"
#include "OpenFromUrlCommon.h"

#include "SumatraLog.h"

// ng: the channel needs a listener thread, which wasm does not have
#if !OS_WASM

// action: "add" | "goto" | "goto-fav" | "next" | "prev" | "page"
// Adds a favorite without the name dialog.
void AddFavoriteSilent(MainWindow* win, int pageNo) {
    TempStr label = win->ctrl->GetPageLabelTemp(pageNo);
    ApplyAddFavorite(win, win->ctrl->GetFilePath(), pageNo, label, {});
}

// "menu" lists the ids of the favorites menu.
bool ControlFavoritesMenu(MainWindow* win, Str action, TempStr* idsOut) {
    if (!str::EqI(action, StrL("menu"))) {
        return false;
    }
    *idsOut = FavoritesMenuIdsTemp(win);
    return true;
}

void ControlTogglePresentation(MainWindow* win) {
    ExecuteCmd(win, CmdTogglePresentationMode);
}

void ControlToggleFullScreen(MainWindow* win) {
    ExecuteCmd(win, CmdToggleFullscreen);
}

void GoToTocItem(MainWindow*, TocItem*);

// orig's TocNavigateResultTemp: follow one outline dest and report the page
// Drag-selects `word` from its first glyph's outer edge to its last
// glyph's (issue #6488): in right-to-left text the first glyph's outer edge is
// its right one. Reports the selected text and the glyph range.
TempStr SelectWordEdgesResultTemp(Str word, int pageNo, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    DisplayModel* dm = gWindows[0]->AsFixed();
    if (!dm || !dm->textSelection) {
        return fail(StrL("NOTREADY no-doc"));
    }
    if (!dm->ValidPageNo(pageNo)) {
        return fail(StrL("ERROR invalid page"));
    }
    Rect* coords = nullptr;
    int textLen = 0;
    Str text = dm->GetEngine()->GetTextForPage(pageNo, &textLen, &coords);
    int wordLen = Utf8CodepointCount(word);
    int first = -1;
    for (int i = 0; i <= textLen - wordLen; i++) {
        if (str::Eq(Utf8SliceByCodepoints(text, i, wordLen), word)) {
            first = i;
            break;
        }
    }
    if (first < 0 || wordLen < 2) {
        return fail(StrL("ERROR word-not-found"));
    }
    int last = first + wordLen - 1;

    // a point inside glyph i, near its edge away from glyph `other`
    auto outerEdge = [&](int i, int other) -> PointF {
        const Rect& r = coords[i];
        float cx = (float)r.x + ((float)r.dx / 2.f);
        float ocx = (float)coords[other].x + ((float)coords[other].dx / 2.f);
        float dx = (float)r.dx * 0.4f;
        return {ocx < cx ? cx + dx : cx - dx, (float)r.y + ((float)r.dy / 2.f)};
    };
    PointF p0 = outerEdge(first, first + 1);
    PointF p1 = outerEdge(last, last - 1);

    for (int i = std::max(first - 2, 0); i <= std::min(last + 2, textLen - 1); i++) {
        const Rect& r = coords[i];
        out.Append(fmt("glyph %d: x=%d dx=%d y=%d dy=%d\n", i, r.x, r.dx, r.y, r.dy));
    }
    out.Append(fmt("p0=%g,%g p1=%g,%g\n", p0.x, p0.y, p1.x, p1.y));

    TextSelection* sel = dm->textSelection;
    sel->Reset();
    sel->StartAt(pageNo, p0.x, p0.y);
    sel->SelectUpTo(pageNo, p1.x, p1.y);
    TempStr selected = sel->ExtractTextTemp(StrL(" "));
    out.Append(
        fmt("OK first=%d last=%d start=%d end=%d\ntext=%s\n", first, last, sel->startGlyph, sel->endGlyph, selected));
    sel->Reset();
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

TempStr TocNavigateResultTemp(int destNo, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return fail(StrL("NOTREADY not-fixed"), 2);
    }
    EngineBase* engine = dm->GetEngine();
    TocTree* toc = engine ? engine->GetToc() : nullptr;
    if (!toc || !toc->root) {
        return fail(StrL("ERROR no-toc"), 1);
    }
    int counter = 0;
    IPageDestination* dest = NthDestInToc(toc->root, destNo, counter);
    if (!dest) {
        return fail(fmt("ERROR no-dest destNo=%d", destNo), 1);
    }
    int expectPage = PageDestGetPageNo(dest);
    if (expectPage <= 0 && dest->loc.chapter >= 1) {
        Location loc = win->ctrl->ResolveDest(dest);
        expectPage = win->ctrl->PageNoFromLocation(loc);
    }
    if (expectPage <= 0) {
        return fail(fmt("ERROR bad-dest-page destNo=%d page=%d", destNo, expectPage), 1);
    }

    // scroll away from page 1 so a leftover offset would land on the wrong page
    if (dm->PageCount() >= 2 && expectPage != 1) {
        dm->GoToPage(1, 0, false);
        dm->ScrollYBy(dm->viewPort.dy / 3, false);
    }

    win->ctrl->HandleLink(dest, win->linkHandler);

    int landed = dm->CurrentPageNo();
    bool ok = landed == expectPage;
    out.Append(fmt("%s dest=%d expect=%d landed=%d\n", ok ? StrL("OK") : StrL("FAIL"), destNo, expectPage, landed));
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

// Select the text of one page so a test can turn it into a highlight.
TempStr SeedTextSelectionResultTemp(int pageNo, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm || !dm->textSelection) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return fail(StrL("ERROR no-tab"), 1);
    }
    if (!dm->ValidPageNo(pageNo)) {
        return fail(fmt("ERROR invalid-page pageNo=%d pageCount=%d", pageNo, dm->PageCount()), 1);
    }

    int textLen = 0;
    dm->GetEngine()->GetTextForPage(pageNo, &textLen);
    if (textLen < 2) {
        return fail(fmt("ERROR no-text pageNo=%d", pageNo), 1);
    }

    DeleteOldSelectionInfo(win, true);
    dm->textSelection->StartAt(pageNo, 0);
    dm->textSelection->SelectUpTo(pageNo, textLen - 1);
    tab->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    win->showSelection = tab->selectionOnPage != nullptr;
    if (!tab->selectionOnPage) {
        return fail(fmt("ERROR empty-selection pageNo=%d", pageNo), 1);
    }

    int first = (*tab->selectionOnPage)[0].pageNo;
    int last = VecLast(*tab->selectionOnPage).pageNo;
    int quads = 0;
    for (SelectionOnPage& sel : *tab->selectionOnPage) {
        if (sel.HasQuad()) {
            quads++;
        }
    }
    out.Append(fmt("OK parts=%d quads=%d first=%d last=%d pageCount=%d\n", len(*tab->selectionOnPage), quads, first,
                   last, dm->PageCount()));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    AppShellInvalidate(win);
    return ToStrTemp(out);
}

// Opening the context menu over text must not move an existing selection.
// Triple-click line selection without a window (issue #5712): the TextSelection
// steps of a double-click then a triple-click on the middle of clickWord.
static TempStr TripleClickLineResultTemp(Str pdfPath, Str clickWord, Str expectedLine, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (str::IsEmptyOrWhiteSpace(pdfPath) || str::IsEmptyOrWhiteSpace(clickWord) ||
        str::IsEmptyOrWhiteSpace(expectedLine)) {
        return StrL("ERROR missing pdf, clickWord, or expectedLine\n");
    }

    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        return fmt("ERROR engine-create-failed pdf=%s\n", pdfPath);
    }

    const int pageNo = 1;
    double x = 0;
    double y = 0;
    if (!FindWordCenter(engine, pageNo, clickWord, &x, &y)) {
        SafeEngineRelease(&engine);
        return fmt("ERROR word-not-found word=%s\n", clickWord);
    }

    TempStr selected;
    TempStr trimmedText;
    {
        TextSelection ts(engine);
        ts.SelectWordAt(pageNo, x, y);
        ts.SelectLineAt(pageNo, x, y);
        selected = ts.ExtractTextTemp(StrL(" "));

        // the old mouse-up bug: re-selecting to the click point trims the line
        TextSelection trimmed(engine);
        trimmed.SelectWordAt(pageNo, x, y);
        trimmed.SelectLineAt(pageNo, x, y);
        trimmed.SelectUpTo(pageNo, x, y);
        trimmedText = trimmed.ExtractTextTemp(StrL(" "));
    }
    SafeEngineRelease(&engine);

    if (str::Eq(trimmedText, expectedLine)) {
        return fmt("ERROR trim-check-failed trimmed=%s\n", trimmedText);
    }
    if (!str::Eq(selected, expectedLine)) {
        return fmt("FAIL selected=%s expected=%s\n", selected, expectedLine);
    }
    *exitCodeOut = 0;
    return fmt("OK selected=%s\n", selected);
}

// The text engine answers before the first layout. Tests retry NOTREADY.
static bool PageLaidOut(DisplayModel* dm, int pageNo) {
    PageInfo* pi = dm ? dm->GetPageInfo(pageNo) : nullptr;
    return pi && pi->isShown && !pi->pageOnScreen.IsEmpty();
}

// tests/issue-5881.ts: a click on empty page drops the text selection
TempStr ClickClearsSelectionResultTemp(Str word, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(word)) {
        return fail(StrL("ERROR missing word"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return fail(StrL("NOTREADY no-doc"));
    }
    const int pageNo = 1;
    double wx = 0, wy = 0;
    if (!FindWordCenter(dm->GetEngine(), pageNo, word, &wx, &wy)) {
        return fail(StrL("ERROR word-not-found"));
    }
    if (!PageLaidOut(dm, pageNo)) {
        return fail(StrL("NOTREADY no-layout"));
    }

    WindowTab* tab = win->CurrentTab();
    DeleteOldSelectionInfo(win, true);
    dm->textSelection->StartAt(pageNo, wx, wy);
    dm->textSelection->SelectUpTo(pageNo, wx, wy);
    dm->textSelection->SelectWordAt(pageNo, wx, wy);
    tab->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    win->showSelection = tab->selectionOnPage != nullptr;

    bool isTextOnly = false;
    TempStr selected = str::DupTemp(GetSelectedTextTemp(tab, StrL(" "), isTextOnly));
    if (len(selected) == 0) {
        return fail(StrL("ERROR empty-selection"));
    }

    Point pt = FindEmptySpotOnPage(win, dm, pageNo);
    if (pt.IsEmpty()) {
        return fail(StrL("ERROR no-empty-spot"));
    }
    DocCanvasClick(win, pt.x, pt.y);

    TempStr after = GetSelectedTextTemp(tab, StrL(" "), isTextOnly);
    bool cleared = (len(after) == 0) && !win->showSelection;
    if (cleared) {
        out.Append(fmt("OK selected=%s cleared at %d,%d\n", selected, pt.x, pt.y));
    } else {
        out.Append(fmt("FAIL selected=%s still=%s showSelection=%d\n", selected, after, (int)win->showSelection));
    }
    if (exitCodeOut) {
        *exitCodeOut = cleared ? 0 : 1;
    }
    return ToStrTemp(out);
}

// tests/rect-selection-drag.ts: a press in a rectangle over text grabs the rect
TempStr RectSelectionDragResultTemp(Str word, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(word)) {
        return fail(StrL("ERROR missing word"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return fail(StrL("NOTREADY no-doc"));
    }
    const int pageNo = 1;
    double wx = 0, wy = 0;
    if (!FindWordCenter(dm->GetEngine(), pageNo, word, &wx, &wy)) {
        return fail(StrL("ERROR word-not-found"));
    }
    if (!PageLaidOut(dm, pageNo)) {
        return fail(StrL("NOTREADY no-layout"));
    }
    Point center = dm->CvtToScreen(pageNo, PointF((float)wx, (float)wy));

    WindowTab* tab = win->CurrentTab();
    DeleteOldSelectionInfo(win, true);
    int half = 40;
    Rect rc(center.x - half, center.y - (half / 2), half * 2, half);
    tab->selectionOnPage = SelectionOnPage::FromRectangle(dm, rc);
    win->showSelection = tab->selectionOnPage != nullptr;
    if (!win->showSelection) {
        return fail(StrL("ERROR no-rect-selection"));
    }
    if (!IsRectangularSelection(win)) {
        return fail(StrL("ERROR not-rectangular"));
    }
    if (!dm->IsOverText(center)) {
        return fail(StrL("ERROR press-point-not-over-text"));
    }

    DocCanvasMouseDown(win, center.x, center.y);
    SelectionDragEdge edge = win->selectionDragEdge;
    bool dragging = (win->mouseAction == MouseAction::Selecting) && (edge != SelectionDragEdge::None);
    bool textDrag = win->textDragPending;
    DocCanvasMouseUp(win, center.x, center.y);

    bool ok = dragging && !textDrag;
    if (ok) {
        out.Append(fmt("OK moving rect selection, edge=%d\n", (int)edge));
    } else {
        out.Append(
            fmt("FAIL edge=%d mouseAction=%d textDragPending=%d\n", (int)edge, (int)win->mouseAction, (int)textDrag));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

TempStr ResolveUnsavedChangesResultTemp(Str action, Str path, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg, int code = 1) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    if (str::Eq(action, StrL("save-as"))) {
        WindowTab* tab = gWindows[0]->CurrentTab();
        EngineBase* engine = tab ? tab->GetEngine() : nullptr;
        if (len(path) == 0 || !tab || !engine) {
            return fail(StrL("ERROR save-as needs a path and a document"));
        }
        if (EngineHasUnsavedAnnotations(engine) && !EngineMupdfSaveUpdated(engine, path, {})) {
            return fail(fmt("ERROR save-as '%s' failed", path));
        }
        if (exitCodeOut) {
            *exitCodeOut = 0;
        }
        out.Append(StrL("OK tabs=1\n"));
        return ToStrTemp(out);
    }

    bool discard = str::Eq(action, StrL("discard"));
    bool save = str::Eq(action, StrL("save"));
    if (!discard && !save) {
        return fail(fmt("ERROR unknown action '%s'", action));
    }
    int nTabs = 0;
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            EngineBase* engine = tab ? tab->GetEngine() : nullptr;
            if (engine && EngineHasUnsavedAnnotations(engine)) {
                if (discard) {
                    tab->askedToSaveAnnotations = true;
                } else {
                    BeginOwnSave(tab);
                    if (!EngineMupdfSaveUpdated(engine, {}, {})) {
                        return fail(fmt("ERROR save of '%s' failed", tab->filePath));
                    }
                }
            }
            nTabs++;
        }
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    out.Append(fmt("OK tabs=%d\n", nTabs));
    return ToStrTemp(out);
}

bool ParseArg(PacketReader& r, ControlArg** argOut) {
    u16 typeRaw = 0;
    if (!r.ReadU16(typeRaw)) {
        return false;
    }
    ControlArgType type = (ControlArgType)typeRaw;
    if (type == ControlArgType::End) {
        *argOut = nullptr;
        return true;
    }

    ControlArg* arg = new ControlArg();
    arg->type = type;
    if (type == ControlArgType::Int32) {
        u32 v = 0;
        if (!r.ReadU32(v)) {
            DeleteControlArg(arg);
            return false;
        }
        arg->intVal = (i32)v;
        *argOut = arg;
        return true;
    }
    if (type == ControlArgType::Bytes || type == ControlArgType::String) {
        u32 n = 0;
        if (!r.ReadU32(n)) {
            DeleteControlArg(arg);
            return false;
        }
        u32 extra = (type == ControlArgType::String) ? 1 : 0;
        u8* data = AllocArray<u8>((int)(n + 1));
        if (!r.ReadBytes(data, (size_t)n + extra)) {
            free(data);
            DeleteControlArg(arg);
            return false;
        }
        if (type == ControlArgType::String) {
            arg->str = str::Dup(Str((char*)data, (int)n));
            free(data);
        } else {
            arg->bytes = data;
            arg->bytesLen = n;
        }
        *argOut = arg;
        return true;
    }
    if (type == ControlArgType::List) {
        u16 n = 0;
        if (!r.ReadU16(n)) {
            DeleteControlArg(arg);
            return false;
        }
        arg->list = new Vec<ControlArg*>();
        if (!ParseArgList(r, arg->list, true, n)) {
            DeleteControlArg(arg);
            return false;
        }
        *argOut = arg;
        return true;
    }
    DeleteControlArg(arg);
    return false;
}

// TestWindows target <id> aims the requests that follow at that frame instead
// of the first one, until target 0. A macOS test has no HWND to aim with.
static int gTestTargetId = 0;

static MainWindow* FirstWindow() {
    if (gTestTargetId != 0) {
        for (MainWindow* w : gWindows) {
            if (w && w->testId == gTestTargetId) {
                return w;
            }
        }
        return nullptr;
    }
    return len(gWindows) > 0 ? gWindows[0] : nullptr;
}

// a line a window: what EnumWindows, GetWindowText and the like tell a Windows
// test. The title is last, as it may have spaces.
static TempStr TestWindowsListTemp() {
    str::Builder out;
    int pid = (int)GetCurrProcessId();
    for (MainWindow* w : gWindows) {
        if (!w || w->isBeingClosed) {
            continue;
        }
        Rect r = AppShellWindowScreenRect(w);
        WindowTab* tab = w->CurrentTab();
        Str title = tab ? tab->frameTitle : Str{};
        out.Append(fmt("hwnd=%d class=GpuiSystemMonitor pid=%d visible=1 rect=%d,%d,%d,%d title=%s\n", w->testId, pid,
                       r.x, r.y, r.dx, r.dy, title));
    }
    // and the tool windows, with name= for TestToolWindow
    out.Append(ToolWindowsTestListTemp(pid));
    return str::DupTemp(ToStr(out));
}

static Str MarkupTypeName(AnnotationType tp) {
    switch (tp) {
        case AnnotationType::Highlight:
            return StrL("Highlight");
        case AnnotationType::Underline:
            return StrL("Underline");
        case AnnotationType::Squiggly:
            return StrL("Squiggly");
        case AnnotationType::StrikeOut:
            return StrL("StrikeOut");
        case AnnotationType::Square:
            return StrL("Square");
        case AnnotationType::Circle:
            return StrL("Circle");
        case AnnotationType::Polygon:
            return StrL("Polygon");
        case AnnotationType::PolyLine:
            return StrL("PolyLine");
        case AnnotationType::Line:
            return StrL("Line");
        case AnnotationType::Ink:
            return StrL("Ink");
        case AnnotationType::Stamp:
            return StrL("Stamp");
        case AnnotationType::Redact:
            return StrL("Redact");
        case AnnotationType::FileAttachment:
            return StrL("FileAttachment");
        case AnnotationType::FreeText:
            return StrL("FreeText");
        default:
            return StrL("other");
    }
}

TempStr RefHoverResultTemp(Str action, int x, int y, int pageNo, int* exitCodeOut);

// the inverse: a visibility probe hands back the frame point CanvasToFramePx reported
static Point FramePointToCanvas(MainWindow* win, Point pt) {
    float s = CanvasScale(win);
    if (s <= 0.f) {
        s = 1.f;
    }
    pt.x -= (int)((float)win->canvasRc.x / s + 0.5f);
    pt.y -= (int)((float)win->canvasRc.y / s + 0.5f);
    return pt;
}

// Screen rects and undo state of the annotations the tests edit.
static TempStr MarkupAnnotsResultTemp(Str action, int x, int y, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };
    if (len(gWindows) == 0 || !gWindows[0]) {
        return finish(StrL("NOTREADY no-window\n"), 2);
    }
    MainWindow* win = gWindows[0];
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("NOTREADY no-engine\n"), 2);
    }
    if (str::Eq(action, StrL("erase-ink"))) {
        // the test's point is a frame client point; the eraser wants canvas space
        float s = CanvasScale(win);
        if (s <= 0.f) {
            s = 1.f;
        }
        Point pt((int)(((float)x - (float)win->canvasRc.x) / s), (int)(((float)y - (float)win->canvasRc.y) / s));
        AnnotationPlacementEraseAt(win, pt);
    }
    if (str::Eq(action, StrL("finish-ink"))) {
        FinishInkAnnotationPlacement(win);
    }
    if (str::Eq(action, StrL("cancel-ink"))) {
        CancelAnnotationPlacement(win);
    }
    if (str::Eq(action, StrL("open-embedded"))) {
        int pageNo = dm->CurrentPageNo();
        Vec<IPageElement*> els = engine->GetElements(pageNo);
        IPageDestination* dest = nullptr;
        for (IPageElement* el : els) {
            if (!el || !el->Is(kindPageElementDest)) {
                continue;
            }
            IPageDestination* d = el->AsLink();
            if (d && d->GetKind() == kindDestinationLaunchEmbedded) {
                dest = d;
                break;
            }
        }
        if (!dest) {
            return finish(StrL("ERROR no-embedded-dest\n"), 1);
        }
        win->ctrl->HandleLink(dest, win->linkHandler);
        return finish(StrL("OK\n"), 0);
    }
    Vec<Annotation*> annots;
    EngineMupdfGetLoadedAnnotations(engine, annots);
    int n = 0;
    for (Annotation* a : annots) {
        AnnotationType tp = Type(a);
        bool isMarkup = tp == AnnotationType::Highlight || tp == AnnotationType::Underline ||
                        tp == AnnotationType::Squiggly || tp == AnnotationType::StrikeOut;
        bool isShape = tp == AnnotationType::Square || tp == AnnotationType::Circle || tp == AnnotationType::Polygon ||
                       tp == AnnotationType::PolyLine || tp == AnnotationType::Ink || tp == AnnotationType::Line;
        bool isStamp = tp == AnnotationType::Stamp;
        bool isRedact = tp == AnnotationType::Redact;
        bool isFileAttachment = tp == AnnotationType::FileAttachment;
        bool isFreeText = tp == AnnotationType::FreeText;
        if (!isMarkup && !isShape && !isStamp && !isRedact && !isFileAttachment && !isFreeText) {
            continue;
        }
        Str typeName = MarkupTypeName(tp);
        if (isRedact) {
            Vec<RectF> quads = GetQuadPointsAsRect(a);
            RectF r = GetRect(a);
            Rect screen = CanvasToFramePx(win, dm->CvtToScreen(PageNo(a), r));
            out.Append(fmt("type=%s page=%d quads=%d rect=%g,%g,%g,%g screen=%d,%d,%d,%d\n", typeName, PageNo(a),
                           len(quads), r.x, r.y, r.dx, r.dy, screen.x, screen.y, screen.dx, screen.dy));
            for (int i = 0; i < len(quads); i++) {
                RectF qr = quads[i];
                out.Append(fmt("rect=%g,%g,%g,%g\n", qr.x, qr.y, qr.dx, qr.dy));
            }
            n++;
            continue;
        }
        if (isShape || isStamp || isFileAttachment || isFreeText) {
            RectF r = GetRect(a);
            Rect screen = CanvasToFramePx(win, dm->CvtToScreen(PageNo(a), r));
            out.Append(fmt("type=%s page=%d rect=%g,%g,%g,%g screen=%d,%d,%d,%d\n", typeName, PageNo(a), r.x, r.y, r.dx,
                           r.dy, screen.x, screen.y, screen.dx, screen.dy));
            if (tp == AnnotationType::PolyLine || tp == AnnotationType::Polygon) {
                Vec<PointF> pts = GetVertices(a);
                bool closed = len(pts) > 2 && pts[0] == VecLast(pts);
                out.Append(fmt("polyline vertices=%d closed=%d pts=", len(pts), closed ? 1 : 0));
                for (int i = 0; i < len(pts); i++) {
                    out.Append(fmt(i == 0 ? "%g,%g" : ";%g,%g", pts[i].x, pts[i].y));
                }
                out.Append(StrL("\n"));
            }
            if (tp == AnnotationType::Ink) {
                Vec<int> strokeCounts;
                Vec<PointF> points;
                GetInkList(a, strokeCounts, points);
                out.Append(fmt("ink strokes=%d points=%d opacity=%d width=%d\n", len(strokeCounts), len(points),
                               Opacity(a), BorderWidth(a)));
                if (len(points) > 0) {
                    float x0 = points[0].x;
                    float y0 = points[0].y;
                    float x1 = x0;
                    float y1 = y0;
                    for (PointF p : points) {
                        if (p.x < x0) {
                            x0 = p.x;
                        }
                        if (p.y < y0) {
                            y0 = p.y;
                        }
                        if (p.x > x1) {
                            x1 = p.x;
                        }
                        if (p.y > y1) {
                            y1 = p.y;
                        }
                    }
                    out.Append(fmt("inkRect=%g,%g,%g,%g\n", x0, y0, x1 - x0, y1 - y0));
                }
            }
            n++;
            continue;
        }
        Vec<RectF> quads = GetQuadPointsAsRect(a);
        out.Append(fmt("type=%s page=%d quads=%d\n", typeName, PageNo(a), len(quads)));
        out.Append(StrL("color="));
        SerializePdfColor(GetColor(a), out);
        out.Append(StrL("\n"));
        for (int i = 0; i < len(quads); i++) {
            RectF r = quads[i];
            out.Append(fmt("rect=%g,%g,%g,%g\n", r.x, r.y, r.dx, r.dy));
            Rect screen = CanvasToFramePx(win, dm->CvtToScreen(PageNo(a), r));
            out.Append(fmt("screen=%d,%d,%d,%d\n", screen.x, screen.y, screen.dx, screen.dy));
        }
        n++;
    }
    out.Append(fmt("n=%d\n", n));
    out.Append(fmt("annotations=%d\n", len(annots)));
    {
        Str pageText = engine->GetTextForPage(1);
        str::Builder collapsed;
        bool space = false;
        for (int i = 0; i < len(pageText); i++) {
            char c = pageText.s[i];
            if (c == '\r' || c == '\n' || c == '\t') {
                if (!space && len(collapsed) > 0) {
                    collapsed.AppendChar(' ');
                    space = true;
                }
                continue;
            }
            collapsed.AppendChar(c);
            space = false;
        }
        out.Append(fmt("page1text=%s\n", ToStrTemp(collapsed)));
    }
    int canUndo = EngineCanUndoRedo(engine, UndoDir::Undo, EngineWait::Wait) ? 1 : 0;
    int canRedo = EngineCanUndoRedo(engine, UndoDir::Redo, EngineWait::Wait) ? 1 : 0;
    int modified = EngineHasUnsavedAnnotations(engine) ? 1 : 0;
    out.Append(fmt("undo canUndo=%d canRedo=%d modified=%d\n", canUndo, canRedo, modified));
    bool selectedHover = tab->selectedAnnotation && tab->selectedAnnotation == win->annotationUnderCursor;
    out.Append(fmt("state selected=%d hover=%d editToolbar=%d notification=%d selectedHover=%d\n",
                   tab->selectedAnnotation ? 1 : 0, win->annotationUnderCursor ? 1 : 0,
                   win->pdfAnnotationsToolbarEnabled ? 1 : 0, 0, selectedHover ? 1 : 0));
    out.Append(AnnotEditToolbarStateTemp(win));
    out.Append(AnnotFilterToolbarStateTemp(win));
    out.Append(AnnotationHoverOverlayStateTemp(win));
    out.Append(AnnotationPlacementStateTemp(win));
    TempStr FreeTextInPlaceEditStateTemp(MainWindow * win);
    out.Append(FreeTextInPlaceEditStateTemp(win));
    TempStr AnnotColorPopupStateTemp(MainWindow * win);
    out.Append(AnnotColorPopupStateTemp(win));
    return finish({}, 0);
}

TempStr HomeSelectionForWindowTemp(int* exitCodeOut, int winIdx);

// Current chapter/page and chapter table state of the first window's doc.
TempStr ChapterInfoResultTemp(int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!win) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    if (!win->IsDocLoaded() || !win->ctrl) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    DocController* ctrl = win->ctrl;
    Location cur = ctrl->CurrentLocation();
    int laidOut = 0;
    DisplayModel* dm = ctrl->AsFixed();
    if (dm && dm->GetEngine()) {
        laidOut = dm->GetEngine()->ChaptersLaidOut();
    }
    bool chapterUi = ShowChapterUi(ctrl);
    out.Append(
        fmt("OK chapter=%d page=%d chapterCount=%d chapterPageCount=%d pageCount=%d hasChapters=%d "
            "laidOut=%d chapterUi=%d\n",
            cur.chapter, cur.page, ctrl->ChapterCount(), ctrl->ChapterPageCount(cur.chapter), ctrl->PageCount(),
            ctrl->HasChapters() ? 1 : 0, laidOut, chapterUi ? 1 : 0));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Sidebar column vs canvas, in frame coordinates. Hidden panels report x=-1,
// matching orig's invisible child windows.
static TempStr SidebarLayoutResultTemp(int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!win) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    bool pref = gSettings && gSettings->sidebarOnOppositeSide;
    bool topVis = win->uiState.tocVisible;
    bool bottomVis = win->uiState.favVisible;
    WindowTab* tab = win->CurrentTab();
    Str topView = tab ? SidebarContentToStr(tab->sidebarContent) : StrL("none");
    Str bottomView = SidebarContentToStr(win->sidebarBottomContent);
    int topX = -1;
    int bottomX = -1;
    int canvasX = win->canvasRc.x;
    if (topVis || bottomVis) {
        int sideX = AppShellSidebarOnRight() ? canvasX + win->canvasRc.dx + kSplitterDx : AppShellFrameBorder(win);
        if (topVis) {
            topX = sideX;
        }
        if (bottomVis) {
            bottomX = sideX;
        }
    }
    return finish(fmt("OK pref=%d topVis=%d bottomVis=%d topX=%d bottomX=%d canvasX=%d topView=%s bottomView=%s",
                      pref ? 1 : 0, topVis ? 1 : 0, bottomVis ? 1 : 0, topX, bottomX, canvasX, topView, bottomView),
                  0);
}

// A blank strip of pages 1 and 2 as one selection image, and how many of its
// pixels are white. tests/render-selections-8bpp.ts.
TempStr RenderSelectionsResultTemp(int* exitCodeOut) {
    auto fail = [&](Str msg, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return msg;
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm || dm->PageCount() < 2) {
        return fail(StrL("NOTREADY need-two-pages"), 2);
    }

    Vec<SelectionOnPage> sels;
    RectF r(72, 300, 200, 40);
    VecAppend(sels, SelectionOnPage(1, &r, nullptr));
    VecAppend(sels, SelectionOnPage(2, &r, nullptr));
    Pixmap* px = RenderSelectionsAsPixmap(dm, sels);
    if (!px || !px->data) {
        FreePixmap(px);
        return fail(StrL("ERROR no-bitmap"), 1);
    }
    int white = 0;
    int total = px->width * px->height;
    if (px->format == PixmapFormat::BGRA8) {
        for (int y = 0; y < px->height; y++) {
            const u32* row = (const u32*)(px->data + ((size_t)y * px->stride));
            for (int x = 0; x < px->width; x++) {
                if ((row[x] & 0xffffff) == 0xffffff) {
                    white++;
                }
            }
        }
    }
    TempStr res = fmt("OK w=%d h=%d format=%d white=%d total=%d", px->width, px->height, (int)px->format, white, total);
    FreePixmap(px);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return res;
}

// Each page's width, and where the top-level bookmarks point.
// tests/sidebar-thumbnails.ts gives every page a unique width.
TempStr PageInfoResultTemp(int* exitCodeOut) {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm) {
        if (exitCodeOut) {
            *exitCodeOut = 2;
        }
        return str::DupTemp(StrL("NOTREADY no-document"));
    }
    str::Builder out;
    EngineBase* engine = dm->GetEngine();
    out.Append(fmt("pages=%d widths=", engine->PageCount()));
    for (int i = 1; i <= engine->PageCount(); i++) {
        out.Append(fmt(i == 1 ? "%d" : ",%d", (int)lroundf(engine->PageMediabox(i).dx)));
    }
    out.Append(StrL(" toc="));
    TocTree* toc = engine->GetToc();
    for (TocItem* it = toc && toc->root ? toc->root->child : nullptr; it; it = it->next) {
        out.Append(fmt("%s:%d;", it->title, it->pageNo));
    }
    out.Append(StrL(" rotations="));
    for (int i = 1; i <= engine->PageCount(); i++) {
        out.Append(fmt(i == 1 ? "%d" : ",%d", dm->PageRotation(i)));
    }
    PageInfo* cur = dm->GetPageInfo(dm->CurrentPageNo());
    Rect onScreen = cur ? cur->pageOnScreen : Rect{};
    out.Append(fmt(" screen=%d,%d", onScreen.dx, onScreen.dy));
    // where the top of the view is on the current page, in page coordinates
    // (tests/issue-6678.ts)
    PointF viewTop = dm->CvtFromScreen(Point(0, 0), dm->CurrentPageNo());
    out.Append(fmt(" page=%d viewTop=%d", dm->CurrentPageNo(), (int)lroundf(viewTop.y)));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return fmt("OK %s", ToStrTemp(out));
}

// Corners of the image Copy Image / Save Image would hand out, after the
// page's transform (issue #6214).
TempStr ImageOrientationResultTemp(Str pdfPath, int pageNo, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        out.AppendChar('\n');
        return ToStrTemp(out);
    };
    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        return fail(StrL("ERROR engine-create-failed"));
    }
    if (!engine->BenchLoadPage(pageNo)) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR page-load-failed"));
    }
    IPageElement* imgEl = nullptr;
    Vec<IPageElement*> els = engine->GetElements(pageNo);
    for (IPageElement* el : els) {
        if (el && el->Is(kindPageElementImage)) {
            imgEl = el;
            break;
        }
    }
    if (!imgEl) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR no-image-element"));
    }
    Str origData = engine->GetImageDataForPageElement(imgEl);
    int dataLen = len(origData);
    str::Free(origData);
    Pixmap* px = PageElementImagePixmap(engine, imgEl);
    SafeEngineRelease(&engine);
    if (!px) {
        return fail(StrL("ERROR no-image"));
    }
    if (!px->data) {
        FreePixmap(px);
        return fail(StrL("ERROR no-pixmap"));
    }
    int w = px->width;
    int h = px->height;
    out.Append(fmt("w=%d h=%d data=%d tl=%s tr=%s bl=%s br=%s\n", w, h, dataLen, PixmapRgbHexTemp(px, 0, 0),
                   PixmapRgbHexTemp(px, w - 1, 0), PixmapRgbHexTemp(px, 0, h - 1), PixmapRgbHexTemp(px, w - 1, h - 1)));
    FreePixmap(px);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Reload a 2-page file, then a 1-page file, and report the page-info tip.
// LoadDocument refreshes it (issue #2252).
static TempStr PageInfoOverlayResultTemp(Str pathTwoPages, Str pathOnePage, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (len(pathTwoPages) == 0 || len(pathOnePage) == 0) {
        return fail(StrL("ERROR missing-paths"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    if (!win) {
        return fail(StrL("NOTREADY no-window"));
    }

    LoadDocument(win, pathTwoPages, LoadPrefs::DontSave, LoadReuse::CurrentTab);
    if (!win->IsDocLoaded() || !win->ctrl || win->ctrl->PageCount() != 2) {
        return fail(StrL("ERROR two-page-load"));
    }

    if (!win->pageInfoWanted) {
        win->pageInfoWanted = true;
        ShowPageInfoIfWanted(win);
    }
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!wnd) {
        return fail(StrL("ERROR no-overlay"));
    }
    TempStr msg = NotificationGetMessageTemp(wnd);
    if (!str::Contains(msg, StrL("/ 2"))) {
        out.Append(fmt("FAIL before-reload msg=%s\n", msg));
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    }

    LoadDocument(win, pathOnePage, LoadPrefs::DontSave, LoadReuse::CurrentTab);
    if (!win->IsDocLoaded() || !win->ctrl || win->ctrl->PageCount() != 1) {
        return fail(StrL("ERROR one-page-load"));
    }
    wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!wnd) {
        return fail(StrL("ERROR overlay-gone"));
    }
    msg = NotificationGetMessageTemp(wnd);
    bool ok = str::Contains(msg, StrL("/ 1")) && !str::Contains(msg, StrL("/ 2"));
    if (ok) {
        out.Append(fmt("OK msg=%s\n", msg));
    } else {
        out.Append(fmt("FAIL after-reload msg=%s\n", msg));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

// orig posts WM_CLOSE. There is no frame wndproc, so post the same close.
static void TestPostCloseWindow(MainWindow* win) {
    CloseWindowIfCan(win, true);
}

// The frame's non-client strips, in window coordinates. Maximized, DWM's
// overhang is outside the work area and must stay unpainted.
TempStr FrameNcStripsResultTemp(int* exitCodeOut) {
    auto finish = [exitCodeOut](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    MainWindow* win = FirstWindow();
    Rect wr{};
    int clientX = 0;
    int clientY = 0;
    int clientDx = 0;
    int clientDy = 0;
    bool zoomed = false;
#if OS_WIN
    HWND hwnd = win ? AppShellNativeHwnd(win) : nullptr;
    if (!hwnd) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    zoomed = IsZoomed(hwnd);
    if (!zoomed) {
        wr = HwndWindowRect(hwnd);
        Rect cr = HwndClientRect(hwnd);
        Point clientScreen = HwndClientToScreen(hwnd, Point(0, 0));
        clientX = clientScreen.x - wr.x;
        clientY = clientScreen.y - wr.y;
        clientDx = cr.dx;
        clientDy = cr.dy;
    }
#else
    if (!win || !win->gpuiWin) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    wr = FromGpui(gp::WindowFrameBounds(win->gpuiWin));
    Rect cr = FromGpui(gp::WindowContentBounds(win->gpuiWin));
    if (wr.IsEmpty() || cr.IsEmpty()) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    clientX = cr.x - wr.x;
    clientY = cr.y - wr.y;
    clientDx = cr.dx;
    clientDy = cr.dy;
#endif
    Vec<Rect> strips;
    if (!zoomed) {
        int bottomNcTop = clientY + clientDy;
        int rightNcLeft = clientX + clientDx;
        if (clientY > 0) {
            VecAppend(strips, Rect{0, 0, wr.dx, clientY});
        }
        if (bottomNcTop < wr.dy) {
            VecAppend(strips, Rect{0, bottomNcTop, wr.dx, wr.dy - bottomNcTop});
        }
        if (clientX > 0) {
            VecAppend(strips, Rect{0, clientY, clientX, bottomNcTop - clientY});
        }
        if (rightNcLeft < wr.dx) {
            VecAppend(strips, Rect{rightNcLeft, clientY, wr.dx - rightNcLeft, bottomNcTop - clientY});
        }
    }
    str::Builder sb;
    sb.Append(fmt("zoomed=%d strips=%d", zoomed ? 1 : 0, len(strips)));
    for (Rect& r : strips) {
        sb.Append(fmt(" %d,%d,%d,%d", r.x, r.y, r.dx, r.dy));
    }
    return finish(0, ToStrTemp(sb));
}

// Orig's canvas DefWindowProc handed this wheel back to the frame.
TempStr WheelWhileClosingResultTemp(int* exitCodeOut) {
    auto finish = [exitCodeOut](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    MainWindow* win = FirstWindow();
    if (!win || !win->IsDocLoaded()) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-document")));
    }
#if OS_WIN
    HWND hwnd = AppShellNativeHwnd(win);
    if (!hwnd) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    win->isBeingClosed = true;
    SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    if (IsMainWindowValid(win)) {
        win->isBeingClosed = false;
    }
#endif
    return finish(0, str::DupTemp(StrL("OK")));
}

int HomeSearchFontPx(MainWindow* win);

#if OS_WIN
static int DpiFontHeight(PlatformFont* font) {
    return font ? PlatformFontLineHeight(font) : 0;
}

// orig's DpiResultTemp. The hidden window is created after DpiSet, so a
// not-yet-visible root reports that layout DPI instead of the monitor.
static TempStr DpiResultTemp(Str action, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (str::Eq(action, StrL("hidden"))) {
        DpiScope dpiScope(240, 240);
        HWND hwnd = CreateWindowExW(0, L"STATIC", L"DPI test", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        int layoutDpi = DpiGet();
        int windowDpi = hwnd ? RoundUp(DpiGetForHwnd(hwnd), 4) : 0;
        int fontDy = DpiFontHeight(GetDefaultGuiFont());
        if (hwnd) {
            DestroyWindow(hwnd);
        }
        out.Append(fmt("layout=%d window=%d font=%d\n", layoutDpi, windowDpi, fontDy));
        return finish(layoutDpi == 240 && windowDpi == 240 && fontDy >= 24 ? 0 : 1);
    }

    // "override 125": DpiGetForHwnd reports 125% with no WM_DPICHANGED, as
    // after an RDP connect; "override 0" goes back to the real DPI
    if (str::StartsWith(action, StrL("override "))) {
        int pct = 0;
        str::Parse(Str(action.s + 9, len(action) - 9), "%d", &pct);
        SetDpiOverride(pct);
        out.Append(fmt("override=%d\n", pct));
        return finish(0);
    }

    if (!str::Eq(action, StrL("state")) || len(gWindows) == 0) {
        out.Append(StrL("ERROR TestDpi expects hidden or state\n"));
        return finish(1);
    }
    MainWindow* win = gWindows[0];
    int findH = FindWindowFontHeight(win);
    if (findH <= 0) {
        findH = FindBarFontHeight(win);
    }
    int findBarDy = FindBarWindowHeight(win);
    // the header's view icons and its close button share one pixel size
    int iconDy = SidebarIconDy(win);
    out.Append(
        fmt("frame=%d current=%d home=%d tocIcon=%d tocEdit=%d tocClose=%d favClose=%d aiLabel=%d aiInput=%d "
            "aiCheckbox=%d aiClose=%d find=%d findBarDy=%d\n",
            AppShellFrameDpi(win), DpiGet(), HomeSearchFontPx(win), iconDy, SidebarFilterFont(win), iconDy, iconDy, 0,
            0, 0, 0, findH, findBarDy));
    return finish(0);
}
#endif

// Mouse-drag text selection of rotated glyphs (issue #4839). Finds `word`,
// presses the first glyph and drags to the last.
// what gpui does for a double-click: a press, and a second press counted
// as a double-click. On macOS Command is the canvas's Ctrl (CanvasCtrlPressed).
void TestDoubleClickAt(MainWindow* win, Point pt, bool ctrl) {
    CanvasSetKeyModifiers(false, ctrl && !OS_DARWIN, ctrl && OS_DARWIN);
    DocCanvasMouseDown(win, pt.x, pt.y);
    DocCanvasMouseUp(win, pt.x, pt.y);
    DocCanvasDoubleClick(win, pt.x, pt.y);
    DocCanvasMouseUp(win, pt.x, pt.y);
    CanvasSetKeyModifiers(false, false, false);
}

TempStr RotatedTextMouseDragResultTemp(Str word, int* exitCodeOut, bool anyText) {
    str::Builder out;
    auto fail = [&](Str msg) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(word)) {
        return fail(StrL("ERROR missing word"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return fail(StrL("NOTREADY no-doc"));
    }
    EngineBase* engine = dm->GetEngine();
    const int pageNo = 1;
    Rect* coords = nullptr;
    QuadF* quads = nullptr;
    int textLen = 0;
    Str text = engine->GetTextForPage(pageNo, &textLen, &coords, &quads);
    if (len(text) == 0 || !coords) {
        return fail(StrL("ERROR no-page-text"));
    }
    int startGlyph = -1;
    int endGlyph = -1;
    int wordLen = Utf8CodepointCount(word);
    for (int i = 0; i <= textLen - wordLen; i++) {
        if (str::Eq(Utf8SliceByCodepoints(text, i, wordLen), word)) {
            startGlyph = i;
            endGlyph = i + wordLen;
            break;
        }
    }
    if (startGlyph < 0) {
        return fail(StrL("ERROR word-not-found"));
    }
    int first = startGlyph;
    int last = endGlyph - 1;
    for (; first < endGlyph && !coords[first].x && !coords[first].dx; first++) {
    }
    for (; last > first && !coords[last].x && !coords[last].dx; last--) {
    }
    if (first >= endGlyph) {
        return fail(StrL("ERROR empty-glyph-boxes"));
    }
    bool firstTilted = quads && quads[first].IsRotated();
    out.Append(fmt("quads=%d firstTilted=%d start=%d end=%d\n", quads ? 1 : 0, firstTilted ? 1 : 0, first, last));

    PointF p0{(float)(coords[first].x + (coords[first].dx / 2.0)), (float)(coords[first].y + (coords[first].dy / 2.0))};
    PointF p1{(float)(coords[last].x + coords[last].dx), (float)(coords[last].y + (coords[last].dy / 2.0))};
    if (quads) {
        // Left of the midline. The center round-trips through integer screen
        // pixels and can land in the next glyph.
        PointF ul = quads[first].ul;
        PointF ur = quads[first].ur;
        PointF c = quads[first].Center();
        p0 = {c.x - ((ur.x - ul.x) * 0.25f), c.y - ((ur.y - ul.y) * 0.25f)};
        // past the last glyph along its baseline so the final letter is included
        p1 = {(quads[last].ur.x + quads[last].lr.x) / 2.f, (quads[last].ur.y + quads[last].lr.y) / 2.f};
    }
    Point s0 = dm->CvtToScreen(pageNo, p0);
    Point s1 = dm->CvtToScreen(pageNo, p1);
    out.Append(fmt("screen0=%d,%d screen1=%d,%d overText0=%d overText1=%d\n", s0.x, s0.y, s1.x, s1.y,
                   dm->IsOverText(s0) ? 1 : 0, dm->IsOverText(s1) ? 1 : 0));
    if (!dm->IsOverText(s0)) {
        return fail(StrL("ERROR start-not-over-text"));
    }

    DeleteOldSelectionInfo(win, true);
    DocCanvasMouseDown(win, s0.x, s0.y);
    int actionDown = (int)win->mouseAction;
    DocCanvasMouseMove(win, s1.x, s1.y);
    DocCanvasMouseUp(win, s1.x, s1.y);
    int actionUp = (int)win->mouseAction;

    WindowTab* tab = win->CurrentTab();
    bool isTextOnly = false;
    TempStr selected = tab ? GetSelectedTextTemp(tab, StrL(" "), isTextOnly) : TempStr{};
    int nrects = (tab && tab->selectionOnPage) ? len(*tab->selectionOnPage) : 0;
    int nQuads = 0;
    int nTilted = 0;
    if (tab && tab->selectionOnPage) {
        for (SelectionOnPage& onPage : *tab->selectionOnPage) {
            if (onPage.HasQuad()) {
                nQuads++;
                if (onPage.quad.IsRotated()) {
                    nTilted++;
                }
            }
        }
    }
    out.Append(fmt("actionDown=%d actionUp=%d isTextOnly=%d nrects=%d nQuads=%d nTilted=%d selected=%s\n", actionDown,
                   actionUp, isTextOnly ? 1 : 0, nrects, nQuads, nTilted, selected));

    bool ok = (actionDown == (int)MouseAction::SelectingText) && isTextOnly && (anyText || nTilted > 0) &&
              str::ContainsI(selected, word);
    if (!ok) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

bool FreeTextInPlaceSetText(MainWindow* win, const WCHAR* text);
bool CommandPaletteSetText(MainWindow* win, const WCHAR* text);
bool FreeTextInPlaceCommitOnChar(MainWindow* win, int ch);

static void ExecuteControlRequest(ControlRequest* req) {
    switch ((ControlCmd)req->cmd) {
        case ControlCmd::Ping:
            AppendArgString(req->results, StrL("pong"));
            AppendArgEnd(req->results);
            break;

        case ControlCmd::Quit:
            // Orig discards first. A dirty tab otherwise waits on the unsaved
            // dialog, and a test that wants the changes saved already did.
            ResolveUnsavedChangesResultTemp(StrL("discard"), {}, nullptr);
            AppendArgInt(req->results, 0);
            AppendArgEnd(req->results);
            // Same path as CmdExit. AppShellQuit() drops the tabs first, and
            // the shutdown save then writes an empty session.
            uitask::Post(MkFunc0Void(OnMenuExit), "ControlQuit");
            break;

        // A notification covers part of the document for a couple of seconds,
        // so a test that reads pixels either waits it out or turns them off.
        case ControlCmd::SetNotificationsEnabled: {
            i32 enabled = 0;
            if (!IntArg(req, 0, enabled)) {
                AppendError(req, StrL("SetNotificationsEnabled expects int enabled"));
                break;
            }
            SetNotificationsEnabled(enabled != 0);
            AppendTestResult(req, 0, enabled ? StrL("OK enabled") : StrL("OK disabled"));
            break;
        }

        case ControlCmd::TestSynctex: {
            i32 line = 0;
            Str pdf = StringArg(req, 0);
            Str src = StringArg(req, 1);
            if (len(pdf) == 0 || len(src) == 0 || !IntArg(req, 2, line)) {
                AppendError(req, StrL("TestSynctex expects string pdf, string source, int line"));
                break;
            }
            AppendTestResult(req, 0, SynctexResultTemp(pdf, src, line));
            break;
        }

        case ControlCmd::TestInverseSearch: {
            i32 page = 0, x = 0, y = 0;
            Str pdf = StringArg(req, 0);
            if (len(pdf) == 0 || !IntArg(req, 1, page) || !IntArg(req, 2, x) || !IntArg(req, 3, y)) {
                AppendError(req, StrL("TestInverseSearch expects string pdf, int page, int x, int y"));
                break;
            }
            AppendTestResult(req, 0, InverseSearchResultTemp(pdf, page, x, y));
            break;
        }

        case ControlCmd::TestSearch: {
            Str pdf = StringArg(req, 0);
            Str needle = StringArg(req, 1);
            Str password = StringArg(req, 2);
            if (len(pdf) == 0 || len(needle) == 0) {
                AppendError(req, StrL("TestSearch expects string pdf, string needle, optional string password"));
                break;
            }
            if (len(password) == 0) {
                password = CliPassword();
            }
            AppendTestResult(req, 0, SearchResultTemp(pdf, needle, password));
            break;
        }

        case ControlCmd::TestFindPageRange: {
            Str pdf = StringArg(req, 0);
            Str needle = StringArg(req, 1);
            i32 first = 0;
            i32 last = 0;
            IntArg(req, 2, first);
            IntArg(req, 3, last);
            Str spec = StringArg(req, 4);
            if (len(pdf) == 0 || len(needle) == 0) {
                AppendError(req, StrL("TestFindPageRange expects string pdf, string needle [, int first, int last [, "
                                      "string spec]]"));
                break;
            }
            int exitCode = 0;
            i32 backward = 0;
            IntArg(req, 5, backward); // optional: 1 searches backward
            FindDirection dir = backward ? FindDirection::Backward : FindDirection::Forward;
            Str res = FindPageRangeResultTemp(pdf, needle, first, last, spec, &exitCode, dir);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDest: {
            i32 destNo = 0;
            Str pdf = StringArg(req, 0);
            if (len(pdf) == 0 || !IntArg(req, 1, destNo)) {
                AppendError(req, StrL("TestDest expects string pdf, int destinationNumber"));
                break;
            }
            AppendTestResult(req, 0, DestResultTemp(pdf, destNo));
            break;
        }

        case ControlCmd::TestNamedDest: {
            Str pdf = StringArg(req, 0);
            Str name = StringArg(req, 1);
            if (len(pdf) == 0 || len(name) == 0) {
                AppendError(req, StrL("TestNamedDest expects string pdf, string name"));
                break;
            }
            AppendTestResult(req, 0, NamedDestResultTemp(pdf, name));
            break;
        }

        case ControlCmd::TestInsertImage: {
            Str pdfPath = StringArg(req, 0);
            Str imagePath = StringArg(req, 1);
            if (len(pdfPath) == 0 || len(imagePath) == 0) {
                AppendError(req, StrL("TestInsertImage expects string pdfPath, string imagePath"));
                break;
            }
            int exitCode = 0;
            Str res = ImageInsertResultTemp(pdfPath, imagePath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRenderPageColors: {
            Str path = StringArg(req, 0);
            if (len(path) == 0) {
                AppendError(req, StrL("TestRenderPageColors expects string path [, int pageNo] [, int zoomPercent] "
                                      "[, int view]"));
                break;
            }
            i32 pageNo = 1;
            i32 zoomPercent = 100;
            i32 view = 0;
            IntArg(req, 1, pageNo);
            IntArg(req, 2, zoomPercent);
            IntArg(req, 3, view);
            RenderTarget target = view ? RenderTarget::View : RenderTarget::Export;
            int exitCode = 0;
            Str res = PageRenderColorsResultTemp(path, &exitCode, pageNo, zoomPercent, target);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestGetToc: {
            Str path = StringArg(req, 0);
            if (len(path) == 0) {
                AppendError(req, StrL("TestGetToc expects string path"));
                break;
            }
            int exitCode = 0;
            Str res = GetTocResultTemp(path, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectionTranslate: {
            i32 backend = 0;
            Str srcLang = StringArg(req, 1);
            Str dstLang = StringArg(req, 2);
            Str text = StringArg(req, 3);
            if (!IntArg(req, 0, backend) || len(text) == 0) {
                AppendError(req, StrL("TestSelectionTranslate expects int backend, strings src, dst, text"));
                break;
            }
            int exitCode = 0;
            Str res = SelectionTranslateResultTemp(backend, srcLang, dstLang, text, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestScrollState: {
            int exitCode = 0;
            Str res = ScrollStateResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTrim: {
            int exitCode = 0;
            Str res = TrimTestResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTrimDialog: {
            int exitCode = 0;
            Str res = TrimDialogTestResultTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestContentEdit: {
            int exitCode = 0;
            Str res = ContentEditTestResultTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2),
                                                StringArg(req, 3), StringArg(req, 4), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFavoriteNav: {
            i32 pageNo = 0;
            IntArg(req, 1, pageNo);
            int exitCode = 0;
            Str res = FavoriteNavResultTemp(StringArg(req, 0), pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTripleClickLineSelect: {
            Str pdf = StringArg(req, 0);
            Str clickWord = StringArg(req, 1);
            Str expectedLine = StringArg(req, 2);
            if (len(pdf) == 0 || len(clickWord) == 0 || len(expectedLine) == 0) {
                AppendError(
                    req, StrL("TestTripleClickLineSelect expects string pdf, string clickWord, string expectedLine"));
                break;
            }
            int exitCode = 0;
            Str res = TripleClickLineResultTemp(pdf, clickWord, expectedLine, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestOpenFromUrl: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            bool ok = win && StartOpenFromUrl(win, StringArg(req, 0), StringArg(req, 1));
            AppendTestResult(req, ok ? 0 : 1, ok ? StrL("OK") : StrL("FAIL"));
            break;
        }

        case ControlCmd::TestMigrateTab: {
            i32 srcWin = 0;
            i32 tabIdx = 0;
            i32 dstWin = 0;
            if (!IntArg(req, 0, srcWin) || !IntArg(req, 1, tabIdx) || !IntArg(req, 2, dstWin)) {
                AppendError(req, StrL("TestMigrateTab expects int srcWin, int tabIdx, int dstWin"));
                break;
            }
            int exitCode = 0;
            Str res = MigrateTabResultTemp(srcWin, tabIdx, dstWin, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTabWidths: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, win ? 0 : 2, win ? TabsUIWidthsTemp(win) : StrL("NOTREADY no-window"));
            break;
        }

        case ControlCmd::TestDrawRectSelection: {
            int exitCode = 0;
            Str res = DrawRectSelectionResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRectSelectionDrag: {
            int exitCode = 0;
            Str res = RectSelectionDragResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestClickClearsSelection: {
            int exitCode = 0;
            Str res = ClickClearsSelectionResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestKeyboardLinkFollow: {
            int exitCode = 0;
            Str res = KeyboardLinkFollowResultTemp(StringArg(req, 0), StringArg(req, 1), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectTextKeyboard: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            // what holds the keys: a focused text field takes the caret keys
            gp::Window* gw = win->gpuiWin;
            int focusId = gw ? (int)gw->focusId : 0;
            gp::InputState* in = gw && gw->input && gw->input->focused ? gw->input : nullptr;
            Str label = in ? FromGpui(in->accessibilityLabel) : Str{};
            Str placeholder = in ? FromGpui(in->accessibilityPlaceholder) : Str{};
            AppendTestResult(req, 0,
                             fmt("%s focusId=%d textFocused=%d textLabel=%s textPlaceholder=%s",
                                 SelectTextKeyboardResultTemp(win), focusId, in ? 1 : 0, label, placeholder));
            break;
        }

        case ControlCmd::TestCadEnhanceColors: {
            Str path = StringArg(req, 0);
            i32 pageNo = 0;
            i32 zoomPercent = 100;
            if (len(path) == 0 || !IntArg(req, 1, pageNo)) {
                AppendError(req, StrL("TestCadEnhanceColors expects string path, int pageNo [, int zoomPercent]"));
                break;
            }
            IntArg(req, 2, zoomPercent);
            int exitCode = 0;
            Str res = CadEnhanceColorsResultTemp(path, pageNo, zoomPercent, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDestZoomNav: {
            i32 destNo = 0;
            i32 startZoomPerc = 0;
            if (!IntArg(req, 0, destNo)) {
                AppendError(req, StrL("TestDestZoomNav expects int destNo (1-based) [, int startZoomPerc]"));
                break;
            }
            IntArg(req, 1, startZoomPerc);
            int exitCode = 0;
            Str res = DestZoomNavResultTemp(destNo, startZoomPerc, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSignatureStatus: {
            MainWindow* win = FirstWindow();
            AppendTestResult(req, 0, win ? SignatureUiStateTemp(win, StringArg(req, 0)) : TempStr{});
            break;
        }

        case ControlCmd::TestLayers: {
            MainWindow* win = FirstWindow();
            AppendTestResult(req, 0, win ? SidebarTestLayers(win, StringArg(req, 0)) : TempStr{});
            break;
        }

        case ControlCmd::TestSelectWordEdges: {
            int pageNo = 1;
            IntArg(req, 1, pageNo);
            int exitCode = 0;
            Str res = SelectWordEdgesResultTemp(StringArg(req, 0), pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTocNavigate: {
            i32 destNo = 1;
            if (!IntArg(req, 0, destNo)) {
                AppendError(req, StrL("TestTocNavigate expects int destNo (1-based)"));
                break;
            }
            int exitCode = 0;
            Str res = TocNavigateResultTemp(destNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTocSidebarNav: {
            i32 destNo = 1;
            if (!IntArg(req, 0, destNo)) {
                AppendError(req, StrL("TestTocSidebarNav expects int destNo (1-based)"));
                break;
            }
            int exitCode = 0;
            Str res = TocSidebarNavResultTemp(destNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMarkdownFollowLink: {
            Str href = StringArg(req, 0);
            i32 follow = 0;
            if (!IntArg(req, 1, follow)) {
                AppendError(req, StrL("TestMarkdownFollowLink expects string href, int follow"));
                break;
            }
            int exitCode = 0;
            Str res = MarkdownFollowLinkResultTemp(href, follow != 0, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMarkdownServed: {
            int exitCode = 0;
            Str res = MarkdownServedResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMarkdownTocNavigate: {
            i32 destNo = 0;
            i32 minScrollY = 1;
            if (!IntArg(req, 0, destNo) || !IntArg(req, 1, minScrollY)) {
                AppendError(req, StrL("TestMarkdownTocNavigate expects int destNo, int minScrollY"));
                break;
            }
            int exitCode = 0;
            Str res = MarkdownTocNavigateResultTemp(destNo, minScrollY, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageInfo: {
            int exitCode = 0;
            Str res = PageInfoResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRenderSelections: {
            int exitCode = 0;
            Str res = RenderSelectionsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSeedTextSelection: {
            i32 pageNo = 1;
            if (!IntArg(req, 0, pageNo)) {
                AppendError(req, StrL("TestSeedTextSelection expects int pageNo (1-based)"));
                break;
            }
            int exitCode = 0;
            Str res = SeedTextSelectionResultTemp(pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestHiddenTabGoToPage: {
            int exitCode = 0;
            Str res = HiddenTabGoToPageResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAIChat: {
            i32 backend = 0;
            Str filePath = StringArg(req, 1);
            Str message = StringArg(req, 2);
            if (!IntArg(req, 0, backend) || len(message) == 0) {
                AppendError(req, StrL("TestAIChat expects int backend, string file, string message"));
                break;
            }
            int exitCode = 0;
            Str res = AIChatTestResultTemp(backend, filePath, message, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAIChatReplay: {
            int exitCode = 0;
            Str res = AIChatTestReplayResultTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTocEditBookmark: {
            int exitCode = 0;
            Str res = TocEditBookmarkResultTemp(StringArg(req, 0), StringArg(req, 1), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTocRows: {
            int exitCode = 0;
            Str res = TocRowsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectedText: {
            int exitCode = 0;
            Str res = SelectedTextResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestStripGroups: {
            if (len(gWindows) == 0 || !gWindows[0]) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            MainWindow* win = gWindows[0];
            Str action = StringArg(req, 0);
            i32 a = 0;
            i32 b = 0;
            i32 c = 0;
            IntArg(req, 1, a);
            IntArg(req, 2, b);
            IntArg(req, 3, c);
            if (str::Eq(action, StrL("drop"))) {
                int groupId = (c >= 1 && c <= len(win->stripGroups)) ? win->stripGroups[c - 1]->id : 0;
                StripGroupDropTab(win, a, b, groupId);
            } else if (str::Eq(action, StrL("move"))) {
                StripGroupMoveTab(win, a);
            } else if (str::Eq(action, StrL("select")) && a >= 0 && a < win->TabCount()) {
                TabsSelect(win, a);
            }
            AppendTestResult(req, 0, StripGroupsStateTemp(win));
            break;
        }

        case ControlCmd::TestIssueReport: {
            Str res;
            if (gForTesting) {
                res = IssueReportDialogTestTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2),
                                                StringArg(req, 3));
            }
            AppendTestResult(req, gForTesting ? 0 : 1, res);
            break;
        }

        case ControlCmd::TestCustomizeToolbar: {
            i32 arg = -1;
            IntArg(req, 1, arg);
            AppendTestResult(req, 0, CustomizeToolbarDialogTestTemp(StringArg(req, 0), arg));
            break;
        }

        case ControlCmd::TestCommentEdit: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, CommentEditTestTemp(win, StringArg(req, 0), StringArg(req, 1)));
            break;
        }

        case ControlCmd::TestCommentHover: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, CommentHoverTestTemp(win, StringArg(req, 0), StringArg(req, 1)));
            break;
        }

        case ControlCmd::TestAnnotMark: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, AnnotMarkTestTemp(win, StringArg(req, 0)));
            break;
        }

        case ControlCmd::TestManageStamps: {
            AppendTestResult(req, 0,
                             ManageStampsDialogTestTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2)));
            break;
        }

        case ControlCmd::TestContentHash: {
            if (str::Eq(StringArg(req, 0), StrL("hooks"))) {
                i32 stallMs = 0;
                i32 delayMs = 0;
                IntArg(req, 1, stallMs);
                IntArg(req, 2, delayMs);
                SetContentHashTestHooks(stallMs, delayMs, StringArg(req, 3));
                i32 relistMs = 0;
                IntArg(req, 4, relistMs);
                SetServerRelistMsForTesting(relistMs);
            }
            AppendTestResult(req, 0, ContentHashStatusTemp());
            break;
        }

        case ControlCmd::TestTouchSel: {
            int exitCode = 0;
            Str res = TouchSelResultTemp(StringArg(req, 0), StringArg(req, 1), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSetSetting: {
            bool ok = SetSettingsValueFromStr(StringArg(req, 0), StringArg(req, 1));
            AppendTestResult(req, ok ? 0 : 1, ok ? StrL("OK") : StrL("ERROR unknown setting"));
            break;
        }

        case ControlCmd::TestLoadDelay: {
            i32 ms = 0;
            IntArg(req, 0, ms);
            AtomicIntSet(&gTestLoadDelayMs, ms);
            AppendTestResult(req, 0, fmt("%d", ms));
            break;
        }

        case ControlCmd::TestWindows: {
            if (str::EqI(StringArg(req, 0), StrL("target"))) {
                i32 id = 0;
                IntArg(req, 1, id);
                gTestTargetId = id;
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // at <x> <y>: the frame a tab released there (client dips of the
            // target frame) lands on, as the tab drop asks; 0 for none of ours
            if (str::EqI(StringArg(req, 0), StrL("at"))) {
                i32 x = 0, y = 0;
                IntArg(req, 1, x);
                IntArg(req, 2, y);
                MainWindow* from = FirstWindow();
                gp::Window* at =
                    from ? gp::WindowAtPoint(from->gpuiWin, gp::Point{(float)x, (float)y}, nullptr) : nullptr;
                int id = 0;
                for (MainWindow* w : gWindows) {
                    if (at && w->gpuiWin == at) {
                        id = w->testId;
                    }
                }
                AppendTestResult(req, 0, fmt("%d", id));
                break;
            }
            AppendTestResult(req, 0, TestWindowsListTemp());
            break;
        }

        case ControlCmd::TestCaptureWindow: {
            Str path = StringArg(req, 0);
            if (len(path) == 0) {
                AppendError(req, StrL("TestCaptureWindow expects string path [, string mode]"));
                break;
            }
            MainWindow* win = FirstWindow();
            bool all = str::Eq(StringArg(req, 1), StrL("all"));
            Str res = FromGpui(gp::WindowCapturePngTemp(win ? win->gpuiWin : nullptr, ToGpui(path), all));
            AppendTestResult(req, str::StartsWith(res, StrL("OK")) ? 0 : 1, res);
            break;
        }

        case ControlCmd::TestSetFormChoice: {
            i32 pageNo = 1;
            i32 idx = 0;
            if (!IntArg(req, 0, pageNo) || !IntArg(req, 1, idx)) {
                AppendError(req, StrL("TestSetFormChoice expects int pageNo, int idx, string value"));
                break;
            }
            int exitCode = 0;
            Str res = SetFormChoiceResultTemp(pageNo, idx, StringArg(req, 2), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDocErrors: {
            int exitCode = 0;
            Str res = DocErrorsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCloneRender: {
            int exitCode = 0;
            Str res = CloneRenderDiffTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestToggleCmd: {
            int exitCode = 0;
            Str res = ToggleCmdResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageInfoBar: {
            int exitCode = 0;
            Str res = PageInfoBarResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageInfoText: {
            int exitCode = 0;
            Str res = PageInfoTextResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestWordCount: {
            int exitCode = 0;
            Str res = WordCountResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDisplayMode: {
            int exitCode = 0;
            Str res = DisplayModeResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDocumentFontList: {
            int exitCode = 0;
            Str res = DocumentFontListResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

#if OS_WIN
        case ControlCmd::TestQuitProcess: {
            i32 pid = 0;
            if (!IntArg(req, 0, pid) || pid <= 0) {
                AppendError(req, StrL("TestQuitProcess expects a process id"));
                break;
            }
            bool gone = KillProcWithId((DWORD)pid, true);
            AppendTestResult(req, gone ? 0 : 1, gone ? StrL("OK") : StrL("still running"));
            break;
        }
#endif

        case ControlCmd::TestChapterLayoutHold: {
            i32 hold = 0;
            if (!IntArg(req, 0, hold)) {
                AppendError(req, StrL("TestChapterLayoutHold expects int hold"));
                break;
            }
            SetChapterLayoutHold(hold != 0);
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestConvertEpubToPdf: {
            Str destPath = StringArg(req, 0);
            i32 pageSizeIdx = 0;
            i32 fontSize = 0;
            if (len(destPath) == 0 || !IntArg(req, 1, pageSizeIdx) || !IntArg(req, 2, fontSize)) {
                AppendError(req, StrL("TestConvertEpubToPdf expects string destPath, int pageSizeIdx, int fontSize"));
                break;
            }
            int exitCode = 0;
            Str res = ConvertEpubToPdfResultTemp(destPath, pageSizeIdx, fontSize, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTemporaryFile: {
            int exitCode = 0;
            Str res = TemporaryFileResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageAdjust: {
            MainWindow* win = FirstWindow();
            i32 brightness = 0;
            i32 contrast = 0;
            bool set = IntArg(req, 0, brightness) && IntArg(req, 1, contrast);
            TempStr res = PageAdjustTestTemp(win ? win->CurrentTab() : nullptr, set, brightness, contrast);
            if (len(res) == 0) {
                AppendError(req, StrL("TestPageAdjust needs an open fixed-page document"));
                break;
            }
            AppendTestResult(req, 0, res);
            break;
        }

        case ControlCmd::TestOpenFileNames: {
            SetTestOpenFileNames(StringArg(req, 0));
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestAIChatSessions: {
            int exitCode = 0;
            Str res = AIChatSessionsTestTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSplitView:
            TestSplitView(req);
            break;
        case ControlCmd::TestFindInFiles:
            TestFindInFiles(req);
            break;
        case ControlCmd::TestPdfAdjustment:
            TestPdfAdjustment(req);
            break;
        case ControlCmd::TestDocumentText:
            SetTestDocumentText(StringArg(req, 0));
            AppendTestResult(req, 0, StrL("OK"));
            break;
        case ControlCmd::TestSaveFileName: {
#if OS_WIN
            SetTestSaveFileName(StringArg(req, 0));
#endif
            // the port's own dialog, where the native one is off or there is none
            SetTestSavePath(StringArg(req, 0));
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestPlaceSignature: {
            i32 x = 0;
            i32 y = 0;
            if (!IntArg(req, 0, x) || !IntArg(req, 1, y)) {
                AppendError(req, StrL("TestPlaceSignature expects int x, int y"));
                break;
            }
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            if (!win || !IsPlacingSignature(win)) {
                AppendTestResult(req, 2, StrL("NOTREADY not-placing"));
                break;
            }
            FinishSignaturePlacement(win, x, y, true);
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestRenameFile: {
            Str dstPath = StringArg(req, 0);
            if (len(dstPath) == 0) {
                AppendError(req, StrL("TestRenameFile expects string dstPath"));
                break;
            }
            int exitCode = 0;
            Str res = RenameFileResultTemp(dstPath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestOpenFiles: {
            Str path = StringArg(req, 0);
            MainWindow* win = FirstWindow();
            if (len(path) == 0 || !win) {
                AppendError(req, StrL("TestOpenFiles expects string path and a window"));
                break;
            }
            OpenDroppedFiles(win, &path, 1);
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestGetPolicies: {
            str::Builder out;
            out.Append(fmt("restricted=%d\n", HasPermission(Perm::RestrictedUse) ? 1 : 0));
            out.Append(fmt("internet=%d\n", HasPermission(Perm::InternetAccess) ? 1 : 0));
            out.Append(fmt("disk=%d\n", HasPermission(Perm::DiskAccess) ? 1 : 0));
            out.Append(fmt("prefs=%d\n", HasPermission(Perm::SavePreferences) ? 1 : 0));
            out.Append(fmt("registry=%d\n", HasPermission(Perm::RegistryAccess) ? 1 : 0));
            out.Append(fmt("printer=%d\n", HasPermission(Perm::PrinterAccess) ? 1 : 0));
            out.Append(fmt("copy=%d\n", HasPermission(Perm::CopySelection) ? 1 : 0));
            out.Append(fmt("fullscreen=%d\n", HasPermission(Perm::FullscreenAccess) ? 1 : 0));
            out.Append(fmt("aichat=%d\n", HasPermission(Perm::AIChat) ? 1 : 0));
            AppendTestResult(req, 0, ToStrTemp(out));
            break;
        }

        case ControlCmd::TestPageBoxes: {
            i32 pageNo = 0;
            IntArg(req, 0, pageNo);
            int exitCode = 0;
            Str res = PageBoxesResultTemp(pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestContextMenuSelection: {
            Str word1 = StringArg(req, 0);
            Str word2 = StringArg(req, 1);
            Str cursorWord = StringArg(req, 2);
            if (len(word1) == 0 || len(word2) == 0 || len(cursorWord) == 0) {
                AppendError(req,
                            StrL("TestContextMenuSelection expects string word1, string word2, string cursorWord"));
                break;
            }
            int exitCode = 0;
            Str res = ContextMenuSelectionResultTemp(word1, word2, cursorWord, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::ResolveUnsavedChanges: {
            Str action = StringArg(req, 0);
            Str path = StringArg(req, 1);
            int exitCode = 0;
            Str res = ResolveUnsavedChangesResultTemp(action, path, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestToggleFormButton: {
            i32 pageNo = 1;
            i32 idx = 0;
            if (!IntArg(req, 0, pageNo) || !IntArg(req, 1, idx)) {
                AppendError(req, StrL("TestToggleFormButton expects int pageNo (1-based), int idx (0-based)"));
                break;
            }
            int exitCode = 0;
            Str res = ToggleFormButtonResultTemp(pageNo, idx, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageComments: {
            Str path = StringArg(req, 0);
            i32 pageNo = 1;
            if (len(path) == 0 || !IntArg(req, 1, pageNo)) {
                AppendError(req, StrL("TestPageComments expects string path, int pageNo"));
                break;
            }
            int exitCode = 0;
            Str res = PageCommentsResultTemp(path, pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestListSigningCerts: {
            int exitCode = 0;
            Str res = ListSigningCertsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSignDocument: {
            Str pdfPath = StringArg(req, 0);
            Str destPath = StringArg(req, 1);
            Str thumbprint = StringArg(req, 2);
            Str certPath = StringArg(req, 3);
            Str certPassword = StringArg(req, 4);
            Str imagePath = StringArg(req, 5);
            i32 appearanceFlags = -1;
            IntArg(req, 6, appearanceFlags);
            i32 certifyLevel = 0;
            IntArg(req, 7, certifyLevel);
            i32 lockFlags = 0; // 1: lock fields, 2: lock document
            IntArg(req, 8, lockFlags);
            if (len(pdfPath) == 0 || len(destPath) == 0) {
                AppendError(req, StrL("TestSignDocument expects string pdfPath, string destPath [, thumbprint] [, "
                                      "certPath] [, password] [, imagePath] [, appearanceFlags] [, certifyLevel] [, "
                                      "lockFlags]"));
                break;
            }
            int exitCode = 0;
            Str res = SignDocumentResultTemp(pdfPath, destPath, thumbprint, certPath, certPassword, imagePath,
                                             appearanceFlags, certifyLevel, lockFlags, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDocumentSignatures: {
            int exitCode = 0;
            Str res = DocumentSignaturesResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindHistory: {
            int exitCode = 0;
            Str res = FindHistoryResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestWindowStateDuringLoad: {
            int exitCode = 0;
            Str res = WindowStateDuringLoadResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindResultPageColumnClip: {
            int exitCode = 0;
            Str res = FindResultPageColumnClipResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestGoToFindMatch: {
            Str word = StringArg(req, 0);
            Str typed = StringArg(req, 1);
            if (len(word) == 0 || len(typed) == 0) {
                AppendError(req, StrL("TestGoToFindMatch expects string word, string typed"));
                break;
            }
            int exitCode = 0;
            Str res = GoToFindMatchResultTemp(word, typed, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindResultsOrder: {
            Str term = StringArg(req, 0);
            i32 startPage = 0;
            if (len(term) == 0 || !IntArg(req, 1, startPage)) {
                AppendError(req, StrL("TestFindResultsOrder expects string term, int startPage"));
                break;
            }
            int exitCode = 0;
            Str res = FindResultsOrderResultTemp(term, startPage, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindWindowContents: {
            i32 maxRows = 0;
            IntArg(req, 0, maxRows);
            int exitCode = 0;
            Str res = FindWindowContentsResultTemp(maxRows, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestLinkDestHighlight: {
            int exitCode = 0;
            Str res = LinkDestHighlightResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindUiState: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            Str action = StringArg(req, 0);
            if (str::Eq(action, StrL("set")) || str::Eq(action, StrL("caret")) || str::Eq(action, StrL("enter"))) {
                int exitCode = 0;
                Str res = FindEditTestTemp(win, action, StringArg(req, 1), &exitCode);
                AppendTestResult(req, exitCode, res);
                break;
            }
            if (len(action) > 0) {
                int exitCode = 0;
                Str res = FindUiStateResultTemp(action, &exitCode);
                AppendTestResult(req, exitCode, res);
                break;
            }
            AppendTestResult(req, 0, FindStateResultTemp(win));
            break;
        }

        case ControlCmd::TestConvertToImages: {
            Str tmpl = StringArg(req, 0);
            Str pages = StringArg(req, 1);
            if (len(tmpl) == 0) {
                AppendError(req, StrL("TestConvertToImages expects string template, string pages"));
                break;
            }
            // optional; 0 means the dialog's default
            i32 dpi = 0;
            IntArg(req, 2, dpi);
            int exitCode = 0;
            Str res = ConvertPagesToImagesResultTemp(tmpl, pages, dpi, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestConvertToPdf: {
            Str src = StringArg(req, 0);
            Str dst = StringArg(req, 1);
            if (len(src) == 0 || len(dst) == 0) {
                AppendError(req, StrL("TestConvertToPdf expects string srcPath, string destPath"));
                break;
            }
            int exitCode = 0;
            Str res = ConvertImageCollectionToPdfResultTemp(src, dst, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestExtractPages: {
            i32 annotsOnly = 0;
            Str dst = StringArg(req, 0);
            Str pages = StringArg(req, 1);
            IntArg(req, 2, annotsOnly);
            if (len(dst) == 0) {
                AppendError(req, StrL("TestExtractPages expects string destPath, string pages, int annotsOnly"));
                break;
            }
            int exitCode = 0;
            Str res = ExtractPdfPagesResultTemp(dst, pages, annotsOnly, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSaveSelectionAsImage: {
            i32 dpi = 0, pageNo = 0, x = 0, y = 0, dx = 0, dy = 0;
            Str dst = StringArg(req, 0);
            if (len(dst) == 0 || !IntArg(req, 1, dpi) || !IntArg(req, 2, pageNo) || !IntArg(req, 3, x) ||
                !IntArg(req, 4, y) || !IntArg(req, 5, dx) || !IntArg(req, 6, dy)) {
                AppendError(req, StrL("TestSaveSelectionAsImage expects string dest, int dpi, page, x, y, dx, dy"));
                break;
            }
            int exitCode = 0;
            Str res = SaveSelectionAsImageResultTemp(dst, dpi, pageNo, x, y, dx, dy, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMergePdf: {
            // action, arg, n: see MergePdfResultTemp()
            Str action = StringArg(req, 0);
            Str arg = StringArg(req, 1);
            i32 n = 0;
            IntArg(req, 2, n);
            int exitCode = 0;
            Str res = MergePdfResultTemp(action, arg, n, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFrameNcStrips: {
            int exitCode = 0;
            Str res = FrameNcStripsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestWheelWhileClosing: {
            int exitCode = 0;
            Str res = WheelWhileClosingResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCanvasFlags: {
            Str action = StringArg(req, 0);
            if (str::EqI(action, StrL("set-grid"))) {
                i32 on = 0;
                IntArg(req, 1, on);
                SetShowPageGrid(on != 0);
            } else if (str::EqI(action, StrL("reset-grid"))) {
                ResetPageGridToDefaults();
            } else if (str::EqI(action, StrL("set-slant"))) {
                i32 deg = (int)kPageGridDefaultSlant;
                IntArg(req, 1, deg);
                if (PageGrid* pg = PageGridPrefs()) {
                    pg->slant = PageGridClampSlant((float)deg);
                }
                RedrawAllWindows();
            } else if (str::EqI(action, StrL("probe-grid"))) {
                MainWindow* win = FirstWindow();
                AppendTestResult(req, 0, PageGridProbeTemp(win ? win->AsFixed() : nullptr));
                break;
            } else if (str::EqI(action, StrL("drag-grid"))) {
                Str phase = StringArg(req, 1);
                i32 x = 0;
                i32 y = 0;
                bool hasPt = IntArg(req, 2, x) && IntArg(req, 3, y);
                MainWindow* win = FirstWindow();
                DisplayModel* dm = win ? win->AsFixed() : nullptr;
                if (str::EqI(phase, StrL("down"))) {
                    AppendTestResult(req, 0, fmt("hit=%d", PageGridDragStart(dm, x, y) ? 1 : 0));
                    break;
                }
                if (str::EqI(phase, StrL("move"))) {
                    PageGridDragMove(dm, x, y);
                } else if (str::EqI(phase, StrL("up"))) {
                    if (hasPt) {
                        PageGridDragMove(dm, x, y);
                    }
                    PageGridDragEnd();
                } else if (str::EqI(phase, StrL("cancel"))) {
                    PageGridDragCancel();
                }
            } else if (str::EqI(action, StrL("grid-marks"))) {
                MainWindow* win = FirstWindow();
                AppendTestResult(req, 0, fmt("marks=%d", PageGridMarkPixels(win)));
                break;
            }
            AppendTestResult(req, 0, PageGridStateTemp());
            break;
        }

        case ControlCmd::TestInvokeCommand: {
            Str name = StringArg(req, 0);
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            if (str::EqI(name, StrL("WM_CLOSE"))) {
                PostForWindow(win, TestPostCloseWindow, "TestWM_CLOSE");
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // SB_* codes, same as the canvas wndproc. There is no scrollbar HWND.
            if (str::EqI(name, StrL("WM_HSCROLL")) || str::EqI(name, StrL("WM_VSCROLL"))) {
                bool vert = str::EqI(name, StrL("WM_VSCROLL"));
                i32 code = 0;
                i32 thumb = 0;
                IntArg(req, 1, code);
                IntArg(req, 2, thumb);
                ScrollMsg sm = ScrollMsg::None;
                if (code == 4 || code == 5) {
                    sm = ScrollMsg::ThumbTrack;
                } else if (vert) {
                    switch (code) {
                        case 0:
                            sm = ScrollMsg::LineUp;
                            break;
                        case 1:
                            sm = ScrollMsg::LineDown;
                            break;
                        case 2:
                            sm = ScrollMsg::PageUp;
                            break;
                        case 3:
                            sm = ScrollMsg::PageDown;
                            break;
                        case 6:
                            sm = ScrollMsg::Top;
                            break;
                        case 7:
                            sm = ScrollMsg::Bottom;
                            break;
                    }
                } else {
                    switch (code) {
                        case 0:
                            sm = ScrollMsg::LineLeft;
                            break;
                        case 1:
                            sm = ScrollMsg::LineRight;
                            break;
                        case 2:
                            sm = ScrollMsg::PageLeft;
                            break;
                        case 3:
                            sm = ScrollMsg::PageRight;
                            break;
                        case 6:
                            sm = ScrollMsg::Left;
                            break;
                        case 7:
                            sm = ScrollMsg::Right;
                            break;
                    }
                }
                if (sm != ScrollMsg::None) {
                    if (vert && win->IsCurrentTabAbout()) {
                        HomePageOnVScroll(win, sm, thumb);
                    } else if (vert) {
                        CanvasOnVScroll(win, sm, thumb);
                    } else {
                        CanvasOnHScroll(win, sm, thumb);
                    }
                }
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // No new focus: the on-screen keyboard. Keep the contents editor.
            if (str::EqI(name, StrL("WM_KILLFOCUS"))) {
                if (IsEditingAnnotContents(win)) {
                    AnnotContentsKeepOnKillFocus(win);
                }
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // orig's WM_ACTIVATE. wParam is WA_INACTIVE (0) or WA_ACTIVE (1).
            if (str::EqI(name, StrL("WM_ACTIVATE"))) {
                i32 state = 1;
                IntArg(req, 1, state);
                AppShellNoteActivation(win, state != 0);
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // macOS: what a test's WM_SYSCOMMAND or ShowWindow does to the frame
            if (str::EqI(name, StrL("SC_MINIMIZE")) || str::EqI(name, StrL("SC_RESTORE"))) {
                if (win->gpuiWin) {
                    if (str::EqI(name, StrL("SC_MINIMIZE"))) {
                        AppShellMinimizeWindow(win);
                    } else {
                        gp::AppActivate(win->gpuiWin);
                    }
                }
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            // A favorite or another custom command has no name in Commands.h.
            // Tests send its id as "#123".
            int cmdId = 0;
            if (len(name) > 1 && name.s[0] == '#') {
                str::Parse(Str(name.s + 1, name.len - 1), "%d", &cmdId);
            }
            if (cmdId <= 0) {
                cmdId = GetCommandIdByName(name);
            }
            if (cmdId <= 0 && str::IndexOfChar(name, ' ') >= 0) {
                CustomCommand* custom = CreateCommandFromDefinition(name);
                if (custom) {
                    cmdId = custom->id;
                }
            }
            if (cmdId <= 0) {
                AppendError(req, StrL("TestInvokeCommand expects a command name"));
                break;
            }
            i32 x = 0;
            i32 y = 0;
            // ng: an optional fourth argument is the index of the main window
            // the command is for. (-1, -1) means no point; any other point,
            // including one above the canvas, is delivered as on Windows.
            i32 winIdx = 0;
            if (IntArg(req, 3, winIdx) && winIdx > 0 && winIdx < len(gWindows)) {
                win = gWindows[winIdx];
            }
            if (IntArg(req, 1, x) && IntArg(req, 2, y) && !(x == -1 && y == -1)) {
                ExecuteCmdAtPoint(win, cmdId, Point{x, y});
            } else {
                ExecuteCmd(win, cmdId);
            }
            AppendTestResult(req, 0, fmt("OK handled=%d", gLastCmdFellThrough ? 0 : 1));
            break;
        }

        // ng: orig reports the win32 child window rects. The shell has no
        // child windows, so these are the rects it lays the same pieces out in
        // (same names, same format, so one script can diff the two exes)
        case ControlCmd::TestLayout: {
            // ng: with the name of an open tool window, that window's layout
            if (ToolWindowFind(StringArg(req, 0))) {
                AppendTestResult(req, 0, ToolWindowTestTemp(StrL("layout"), StringArg(req, 0), Str{}, 0, 0, 0, 0));
                break;
            }
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            Str action = StringArg(req, 0);
            if (len(action) == 0 || str::EqI(action, StrL("get"))) {
                // report only
            } else if (str::EqI(action, StrL("start")) || str::EqI(action, StrL("reset"))) {
                gLayoutProbe.win = win;
                gLayoutProbe.count = 0;
                gLayoutProbe.active = true;
            } else if (str::EqI(action, StrL("stop"))) {
                gLayoutProbe.active = false;
            } else {
                AppendError(req, fmt("ERROR unknown-action action=%s", action));
                break;
            }
            str::Builder out;
            bool watching = gLayoutProbe.active && gLayoutProbe.win == win;
            out.Append(fmt("OK count=%d watching=%d\n", gLayoutProbe.count, watching ? 1 : 0));
            // ng: the window's screen rect and the two modes that hide the
            // chrome, so a sweep can check fullscreen without a screenshot
            Rect scr = AppShellWindowScreenRect(win);
            out.Append(fmt("window rect=%d,%d,%d,%d maximized=%d fullscreen=%d presentation=%d scale=%.4f\n", scr.x,
                           scr.y, scr.dx, scr.dy, win->isMaximized ? 1 : 0, win->IsFullScreen() ? 1 : 0,
                           (int)win->InPresentation(), CanvasScale(win)));
            WindowTab* titleTab = win->CurrentTab();
            Str frameTitle = titleTab ? titleTab->frameTitle : Str{};
            out.Append(fmt("windowTitle=%s\n", frameTitle));
#if !OS_WIN && !OS_WASM
            // frame-client dips plus this origin are screen pixels, which is
            // what a drop-down's box is reported in
            Rect content = FromGpui(gp::WindowContentBounds(win->gpuiWin));
            out.Append(fmt("content origin=%d,%d\n", content.x, content.y));
#endif
            Rect sysMenu;
            if (AppShellSysMenuRect(win, &sysMenu)) {
                // orig's caption tree: row 0, child 0 is the app icon. visibility 0 is Visible.
                out.Append(fmt("layout path=%s kind=%s visibility=%d rect=%d,%d,%d,%d\n", StrL("caption/0/0"),
                               StrL("captionBtn"), 0, sysMenu.x, sysMenu.y, sysMenu.dx, sysMenu.dy));
            }
            Rect frame = win->frameRc;
            Rect canvas = win->canvasRc;
            bool captionHidden = win->tabsInTitlebar && !gSettings->showCaption && !win->captionOverlayShown;
            int menuDy = (win->isMenuBarVisible && !AppShellNativeMenu() && !captionHidden) ? MenuBarDy() : 0;
            bool column = UseVerticalTabs() && TabsAreVisible(win);
            int tabsDy = !column && TabsAreVisible(win) ? TabBarDy() : 0;
            int toolbarDy = ToolbarDy(win);
            int sidebarDx = (win->uiState.tocVisible || win->uiState.favVisible) ? win->sidebarDx : 0;
            AppendLayoutRect(out, StrL("frame"), true, frame);
            AppendLayoutRect(out, StrL("canvas"), true, canvas);
            Rect findBar = FindBarBounds(win);
            AppendLayoutRect(out, StrL("findBar"), !findBar.IsEmpty(), findBar);
            Rect menuRc{0, 0, frame.dx, menuDy};
            Rect tabsRc{0, menuDy, frame.dx, tabsDy};
            int topDy = menuDy + tabsDy;
            // orig's tabsInTitlebar: both are in the caption
            AppShellCaptionRects(win, &menuRc, &tabsRc, &topDy);
            AppendLayoutRect(out, StrL("menu"), menuDy > 0, menuRc);
            AppendLayoutRect(out, StrL("tabs"), column || tabsDy > 0, column ? TabsUIBounds(win) : tabsRc);
            int border = AppShellFrameBorder(win);
            AppendLayoutRect(out, StrL("toolbar"), toolbarDy > 0,
                             Rect{border, topDy, frame.dx - 2 * border, toolbarDy});
            WindowTab* tab = win->CurrentTab();
            // the Favorites tab fills the canvas; orig reports that panel's hwnd
            bool favAsTab = tab && tab->IsFavoritesTab();
            AppendLayoutRect(out, StrL("favoritesTab"), favAsTab, favAsTab ? canvas : Rect{});
            SidebarContent topContent = tab ? tab->sidebarContent : SidebarContent::Bookmarks;
            int sideX = column ? canvas.x - sidebarDx - kSplitterDx : border;
            if (sidebarDx > 0 && AppShellSidebarOnRight()) {
                sideX = canvas.x + canvas.dx + kSplitterDx;
            }
            Rect sideRc{sideX, column ? canvas.y : topDy, sidebarDx, canvas.dy};
            // SidebarAutoHide: over the canvas edge, and only while shown
            bool floats = AppShellSidebarFloats(win);
            bool sideShown = !floats || win->sidebarOverlayShown;
            if (floats) {
                bool onRight = AppShellSidebarOnRight();
                sideRc = {onRight ? canvas.x + canvas.dx - sidebarDx : canvas.x, canvas.y, sidebarDx, canvas.dy};
            }
            bool topShown = win->uiState.tocVisible && sideShown;
            bool middleShown = win->uiState.middleVisible && sideShown;
            bool bottomShown = win->uiState.favVisible && sideShown;
            AppendLayoutRect(out, SidebarContentToStr(topContent), topShown, sideRc);
            AppendLayoutRect(out, SidebarContentToStr(win->sidebarBottomContent), bottomShown, sideRc);
            // orig names the panes sidebarTop / sidebarBottom, whatever they show
            AppendLayoutRect(out, StrL("sidebarTop"), topShown, sideRc);
            AppendLayoutRect(out, StrL("sidebarMiddle"), middleShown, sideRc);
            AppendLayoutRect(out, StrL("sidebarBottom"), bottomShown, sideRc);
            // dips per document pixel; click tests scale canvas points by this
            out.Append(fmt("canvasScale=%.3f\n", (double)CanvasScale(win)));
            // same range GetScrollInfo reads off the canvas HWND on Windows
            out.Append(fmt("scrollV pos=%d min=%d max=%d page=%d\n", win->scrollV.nPos, win->scrollV.nMin,
                           win->scrollV.nMax, win->scrollV.nPage));
            out.Append(fmt("scrollH pos=%d min=%d max=%d page=%d\n", win->scrollH.nPos, win->scrollH.nMin,
                           win->scrollH.nMax, win->scrollH.nPage));
            out.Append(OverlayScrollbarFindMarkersReportTemp(win->overlayScrollV));
            DisplayModel* dm = win->AsFixed();
            if (dm) {
                out.Append(fmt("renderScale=%.3f\n", (double)dm->renderScale));
                if (auto* current = win->CurrentTab(); current && current->preview.image) {
                    Rect r = current->preview.Bounds(dm->GetViewPort().Size());
                    out.Append(fmt("epubPreview=%d,%d,%d,%d\n", r.x, r.y, r.dx, r.dy));
                }
                out.Append(
                    fmt("pages count=%d spacing=%d,%d\n", dm->PageCount(), dm->pageSpacing.dx, dm->pageSpacing.dy));
                int n = dm->PageCount() < 8 ? dm->PageCount() : 8;
                for (int pageNo = 1; pageNo <= n; pageNo++) {
                    PageInfo* pi = dm->GetPageInfo(pageNo);
                    if (!pi) {
                        continue;
                    }
                    Rect p = pi->pos;
                    // pageOnScreen is canvas space. Tests capture the frame, and
                    // the bars sit outside the viewport, so report the visible page.
                    Rect view(Point(), dm->GetViewPort().Size());
                    Rect vis = pi->pageOnScreen.Intersect(view);
                    Rect s = CanvasToFramePx(win, vis.IsEmpty() ? pi->pageOnScreen : vis);
                    out.Append(fmt("page n=%d shown=%d pos=%d,%d,%d,%d screen=%d,%d,%d,%d\n", pageNo,
                                   pi->isShown ? 1 : 0, p.x, p.y, p.dx, p.dy, s.x, s.y, s.dx, s.dy));
                }
            }
            AppendTestResult(req, 0, ToStrTemp(out));
            break;
        }

        case ControlCmd::TestPerfStats: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            i32 reset = 0;
            IntArg(req, 0, reset);
            TempStr frames = AppShellFrameStatsTemp(win, reset != 0);
            double wrapMs = 0;
            int wrapCount = 0;
            CanvasBmpWrapStats(wrapMs, wrapCount);
            int nEntries = 0;
            i64 budget = 0;
            i64 cacheBytes = gRenderCache ? gRenderCache->CacheBytes(nEntries, &budget) : 0;
            const char* shownWhy = "";
            AppendTestResult(req, 0,
                             fmt("%s bmpWrapMs=%.0f bmpWrapCount=%d cacheEntries=%d cacheKB=%lld cacheBudgetKB=%lld "
                                 "firstPaintMs=%.0f "
                                 "windowShownMs=%.0f "
                                 "windowShownWhy=%s",
                                 frames, wrapMs, wrapCount, nEntries, cacheBytes / 1024, budget / 1024,
                                 CanvasFirstPaintMs(), AppShellStartupShownMs(&shownWhy), Str(shownWhy)));
            break;
        }

        // ng: the six canvas overlays and the two tips are drawn, so there is
        // nothing to read back from the model; this reports their flags and
        // the text of the two notifications instead of a screenshot
        case ControlCmd::TestReadAloudPlaybackBar: {
            // ng: an optional "show" / "hide" (ReadAloudPlaybackBarTestTemp)
            int exitCode = 0;
            Str res = ReadAloudPlaybackBarTestTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestReadingAutoScroll: {
            int exitCode = 0;
            Str res = ReadingAutoScrollBarStateTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestReadingBar: {
            int exitCode = 0;
            Str res = ReadingBarStateTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestOverlayState: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            NotificationWnd* pageInfo = GetNotificationForGroup(win, kNotifPageInfo);
            NotificationWnd* cursorPos = GetNotificationForGroup(win, kNotifCursorPos);
            str::Builder out;
            out.Append(fmt("pageInfo wanted=%d shown=%d msg=%s\n", win->pageInfoWanted ? 1 : 0, pageInfo ? 1 : 0,
                           pageInfo ? NotificationGetMessageTemp(pageInfo) : StrL("")));
            out.Append(fmt("cursorPos shown=%d next=%s msg=%s\n", cursorPos ? 1 : 0, NextCursorPositionUnitName(win),
                           cursorPos ? NotificationGetMessageTemp(cursorPos) : StrL("")));
            out.Append(fmt("pageBoxes=%d images=%d transparencyGrid=%d fitContentArea=%d links=%d\n",
                           win->showPageBoxes ? 1 : 0, ShowImageOutlines() ? 1 : 0, ShowTransparencyGrid() ? 1 : 0,
                           ShowFitContentArea() ? 1 : 0, gSettings->showLinks ? 1 : 0));
            out.Append(fmt("drawn shapes=%d\n", CanvasOverlayShapesDrawn()));
            out.Append(fmt("commandPalette=%d\n", IsCommandPaletteVisible() ? 1 : 0));
            out.Append(fmt("annotTextPopup=%d\n", IsAnnotationTextPopupShown(win) ? 1 : 0));
            AppendTestResult(req, 0, ToStrTemp(out));
            break;
        }

        case ControlCmd::TestSidebarThumbnails: {
            int exitCode = 0;
            Str res = SidebarThumbnailsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRefHover: {
            Str action = StringArg(req, 0);
            i32 x = 0;
            i32 y = 0;
            i32 pageNo = 0;
            IntArg(req, 1, x);
            IntArg(req, 2, y);
            IntArg(req, 3, pageNo);
            int exitCode = 0;
            Str res = RefHoverResultTemp(action, x, y, pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestNavFiles: {
            Str action = StringArg(req, 0);
            i32 idx = -1;
            IntArg(req, 1, idx);
            int exitCode = 0;
            Str res = NavFilesInFolderStateTemp(action, idx, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAnnotFilter: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            Str action = StringArg(req, 0);
            if (str::EqI(action, StrL("set"))) {
                ApplyAnnotFilterText(win, StringArg(req, 1));
            } else if (str::EqI(action, StrL("paint"))) {
                AppShellInvalidate(win);
            } else {
                // ng: not orig's: click / dblclick / key / delete / scroll
                i32 arg = -1;
                i32 mods = 0;
                IntArg(req, 1, arg);
                IntArg(req, 2, mods);
                AnnotFilterTestAction(win, action, arg, mods);
            }
            AppendTestResult(req, 0, AnnotFilterToolbarStateTemp(win));
            break;
        }

        case ControlCmd::TestDdeExecute: {
            Str cmd = StringArg(req, 0);
            bool ok = ExecuteDdeCmds(cmd);
            AppendTestResult(req, ok ? 0 : 1, ok ? StrL("1") : StrL("0"));
            break;
        }

        case ControlCmd::TestSelectTab: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            i32 idx = -1;
            IntArg(req, 0, idx);
            int nTabs = len(win->Tabs());
            if (idx >= nTabs) {
                AppendTestResult(req, 1, fmt("bad tab index %d, count=%d", idx, nTabs));
                break;
            }
            if (idx >= 0) {
                TabsSelect(win, idx);
            }
            int curr = win->CurrentTab() ? win->GetTabIdx(win->CurrentTab()) : -1;
            AppendTestResult(req, 0, fmt("idx=%d count=%d", curr, nTabs));
            break;
        }

        case ControlCmd::TestCurrentTab: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            WindowTab* tab = win->CurrentTab();
            if (!tab || len(tab->filePath) == 0) {
                AppendTestResult(req, 2, StrL("NOTREADY no-tab"));
                break;
            }
            int page = tab->ctrl ? tab->ctrl->CurrentPageNo() : 0;
            TempStr res = fmt("path=%s page=%d", tab->filePath, page);
            if (tab->loadCopyBytesCopied >= 0) {
                res = fmt("%s copied=%d/%d", res, tab->loadCopyBytesCopied, tab->loadCopyBytesTotal);
            }
            if (tab->loadState == WindowTab::LoadState::Loading) {
                res = fmt("%s msg=%s", res, LoadingMessageTemp(tab));
            }
            AppendTestResult(req, 0, res);
            break;
        }

        case ControlCmd::TestCommandVisibility: {
            Str name = StringArg(req, 0);
            int cmdId = GetCommandIdByName(name);
            if (cmdId <= 0) {
                AppendError(req, StrL("TestCommandVisibility expects a command name"));
                break;
            }
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            CommandSurface surface = CommandSurface::Menu;
            Str surf = StringArg(req, 1);
            if (str::EqI(surf, StrL("palette"))) {
                surface = CommandSurface::Palette;
            } else if (str::EqI(surf, StrL("toolbar"))) {
                surface = CommandSurface::Toolbar;
            }
            Point pt{};
            i32 x = 0;
            i32 y = 0;
            if (IntArg(req, 2, x) && IntArg(req, 3, y)) {
                pt = FramePointToCanvas(win, Point{x, y});
            }
            AppCommandCtx ctx = NewAppCommandCtx(win, pt);
            CommandVisibility vis = GetCommandVisibility(cmdId, ctx, surface);
            Str visName = StrL("show");
            if (vis == CommandVisibility::Hide) {
                visName = StrL("hide");
            } else if (vis == CommandVisibility::Disable) {
                visName = StrL("disable");
            }
            AppendTestResult(req, 0, fmt("cmd=%s vis=%s", name, visName));
            break;
        }

        case ControlCmd::TestAdvSettingsRows: {
            Str action = StringArg(req, 0);
            i32 arg = 0;
            IntArg(req, 1, arg);
            if (len(action) == 0) {
                AppendError(req, StrL("TestAdvSettingsRows expects string action [, int rows]"));
                break;
            }
            int exitCode = 0;
            Str res = AdvSettingsRowsResultTemp(action, arg, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMainMenu: {
            MainWindow* win = FirstWindow();
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            RebuildMenuIfDirty(win);
            if (str::EqI(StringArg(req, 0), StrL("history"))) {
                AppendTestResult(req, 0, FileHistoryMenuIdsTemp(win));
                break;
            }
            bool installed = str::EqI(StringArg(req, 0), StrL("installed"));
            AppendTestResult(req, 0, MainMenuResultTemp(win, installed));
            break;
        }

        case ControlCmd::TestCommandPalette: {
            int exitCode = 0;
            Str res = CommandPaletteStateTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestContextMenuAt: {
            MainWindow* win = FirstWindow();
            i32 x = 0;
            i32 y = 0;
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            IntArg(req, 0, x);
            IntArg(req, 1, y);
            // a frame point, as TestMarkupAnnots' screen= reports it
            Point pt = FramePointToCanvas(win, Point{x, y});
            Str name = StringArg(req, 2);
            int invoke = name ? GetCommandIdByName(name) : 0;
            AppendTestResult(req, 0, ContextMenuAtPointResultTemp(win, pt.x, pt.y, invoke));
            break;
        }

        case ControlCmd::TestDocumentProperties: {
            int exitCode = 0;
            Str action = StringArg(req, 0);
            Str res = DocumentPropertiesResultTemp(&exitCode);
            if (str::Eq(action, StrL("buttons"))) {
                res = PropertiesDialogButtonsTemp(&exitCode);
            } else if (str::Eq(action, StrL("text"))) {
                res = PropertiesDialogTextTemp(&exitCode);
            } else if (str::Eq(action, StrL("update-eutl"))) {
                res = PropertiesDialogClickUpdateEutlTemp(&exitCode);
            } else if (str::Eq(action, StrL("cancel-eutl"))) {
                res = PropertiesDialogClickCancelEutlTemp(&exitCode);
            }
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestInput: {
            MainWindow* win = FirstWindow();
            Str kind = StringArg(req, 0);
            // WM_SETTEXT: the edit is a gpui field, and the test's pointer is
            // not this process's.
            if (str::Eq(kind, StrL("text"))) {
                bool ok = false;
                if (win) {
                    WStr w = ToWStrTemp(StringArg(req, 1));
                    // an open palette has the keyboard, over a free-text editor left behind it
                    ok = (IsCommandPaletteVisible() && CommandPaletteSetText(win, w.s)) ||
                         FreeTextInPlaceSetText(win, w.s);
                }
                AppendTestResult(req, ok ? 0 : 1, ok ? StrL("OK") : StrL("ERR text"));
                break;
            }
            i32 a = 0, b = 0, c = 0, d = 0;
            IntArg(req, 1, a);
            IntArg(req, 2, b);
            IntArg(req, 3, c);
            IntArg(req, 4, d);
#if OS_WIN
            // a Windows test names the window it aimed the message at
            // and may repeat it: a burst of wheel notches faster than a request each
            i32 hwnd = 0;
            if (IntArg(req, 5, hwnd) && hwnd != 0) {
                MainWindow* frameWin = AppShellWindowFromHwnd((HWND)(intptr_t)hwnd);
                if (frameWin && str::Eq(kind, StrL("char")) && a == '\n' && FreeTextInPlaceCommitOnChar(frameWin, a)) {
                    AppendTestResult(req, 0, StrL("OK"));
                    break;
                }
                i32 repeat = 1;
                IntArg(req, 6, repeat);
                TempStr res;
                for (int i = 0; i < std::max(repeat, 1); i++) {
                    res = AppShellTestInputHwnd((HWND)(intptr_t)hwnd, kind, a, b, c, d);
                }
                AppendTestResult(req, 0, res);
                break;
            }
#endif
            // WM_CHAR LF commits the in-place editor before gpui sees it.
            if (str::Eq(kind, StrL("char")) && a == '\n' && FreeTextInPlaceCommitOnChar(win, a)) {
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            AppendTestResult(req, 0, AppShellTestInput(win, kind, a, b, c, d));
            break;
        }

        case ControlCmd::TestUiState: {
            Str op = StringArg(req, 0);
            if (len(op) > 0) {
                i32 arg = 0;
                IntArg(req, 1, arg);
                // notifications of the first window: 0 = count, 1 = show an ad-hoc one,
                // 2 / 3 = show one of a test group tied to tab 0 / 1
                if (str::Eq(op, StrL("notif"))) {
                    MainWindow* win = FirstWindow();
                    if (!win) {
                        AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                        break;
                    }
                    static Kind kNotifTestGroup = "notifTestGroup";
                    if (arg == 1) {
                        ShowTemporaryNotification(win, StrL("ad-hoc"), 0);
                    } else if (arg == 2 || arg == 3) {
                        NotificationCreateArgs nargs;
                        nargs.win = win;
                        nargs.groupId = kNotifTestGroup;
                        nargs.tab = win->GetTab(arg - 2);
                        nargs.msg = StrL("grouped");
                        nargs.plainText = true;
                        ShowNotification(nargs);
                    }
                    AppendTestResult(req, 0, fmt("OK count=%d", NotificationCountForWindow(win)));
                    break;
                }
                if (str::Eq(op, StrL("menubuilds"))) {
                    AppendTestResult(req, 0, fmt("OK builds=%d", MenuBuildCount()));
                    break;
                }
                if (str::Eq(op, StrL("tipsizes"))) {
                    AppendTestResult(req, 0, fmt("OK lookups=%d", gTabTooltipSizeLookups));
                    break;
                }
                if (str::Eq(op, StrL("tabmeasures"))) {
                    AppendTestResult(req, 0, fmt("OK measures=%d", gTabTextMeasureCount));
                    break;
                }
                if (str::Eq(op, StrL("toclayouts"))) {
                    AppendTestResult(req, 0, fmt("OK layouts=%d", gTocLayoutCount));
                    break;
                }
                if (str::Eq(op, StrL("ctxcmd"))) {
                    WindowContextMenuCommand(FirstWindow(), arg);
                    AppendTestResult(req, 0, StrL("ok"));
                    break;
                }
#if OS_DARWIN
                // arg: FullScreenTest (0 state, 1 toggle, 2 show / 3 hide the title bar, 4 close borderless)
                if (str::Eq(op, StrL("macfullscreen"))) {
                    AppShellTestFullScreen(FirstWindow(), (FullScreenTest)arg);
                    AppendTestResult(req, 0, AppShellFullScreenStateTemp(FirstWindow()));
                    break;
                }
#endif
                // mac has no HWND to MoveWindow. x,y,dx,dy then the window index.
                if (str::Eq(op, StrL("place"))) {
                    i32 y = 0, dx = 0, dy = 0, winIdx = 0;
                    IntArg(req, 2, y);
                    IntArg(req, 3, dx);
                    IntArg(req, 4, dy);
                    IntArg(req, 5, winIdx);
                    i32 above = 0;
                    IntArg(req, 6, above);
                    MainWindow* placed = (winIdx >= 0 && winIdx < len(gWindows)) ? gWindows[winIdx] : nullptr;
                    if (!placed || dx <= 0 || dy <= 0) {
                        AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                        break;
                    }
                    AppShellPlaceWindow(placed, Rect{arg, y, dx, dy}, false);
                    if (above) {
                        AppShellRaiseAbove(placed);
                    }
                    AppendTestResult(req, 0, StrL("OK"));
                    break;
                }
                AppendTestResult(req, 0, SidebarTestToc(FirstWindow(), op, arg));
                break;
            }
            AppendTestResult(req, 0, AppShellUiStateTemp(FirstWindow()));
            break;
        }

        case ControlCmd::TestToolWindow: {
            if (str::Eq(StringArg(req, 0), StrL("sign-placement"))) {
                AppendTestResult(req, 0, SignDocumentPlacementTemp());
                break;
            }
            if (str::Eq(StringArg(req, 0), StrL("sign-cert-file"))) {
                Str res = SignDocumentUseCertFileTemp();
                AppendTestResult(req, len(res) > 0 ? 0 : 2, len(res) > 0 ? res : StrL("NOTREADY no-dialog"));
                break;
            }
            if (str::Eq(StringArg(req, 0), StrL("sign-checks"))) {
                AppendTestResult(req, 0, SignDocumentChecksTemp());
                break;
            }
            // 0 = all shortcuts, 1 = edit keys only, 2 = none (a dialog is up)
            if (str::Eq(StringArg(req, 0), StrL("dialog-accels"))) {
                MainWindow* win = FirstWindow();
                int accels = win ? (int)DialogsAccelTable(win) : -1;
                AppendTestResult(req, 0, fmt("OK accels=%d", accels));
                break;
            }
            i32 a = 0, b = 0, c = 0, d = 0;
            IntArg(req, 3, a);
            IntArg(req, 4, b);
            IntArg(req, 5, c);
            IntArg(req, 6, d);
            Str res = ToolWindowTestTemp(StringArg(req, 0), StringArg(req, 1), StringArg(req, 2), a, b, c, d);
            AppendTestResult(req, 0, res);
            break;
        }

        case ControlCmd::TestToolbarButtons: {
            int exitCode = 0;
            Str res = ToolbarButtonsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestMarkupAnnots: {
            Str action = StringArg(req, 0);
            i32 x = 0;
            i32 y = 0;
            if (len(action) > 0 && (!IntArg(req, 1, x) || !IntArg(req, 2, y))) {
                AppendError(req, StrL("TestMarkupAnnots expects action, x, y"));
                break;
            }
            int exitCode = 0;
            Str res = MarkupAnnotsResultTemp(action, x, y, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAnnotEditorLayout: {
            int exitCode = 0;
            Str res = AnnotEditorLayoutResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestHomeSelection: {
            // a window index selects which frame to describe. It follows the
            // view-mode string when that is present.
            Str mode = StringArg(req, 0);
            i32 winIdx = 0;
            if (len(mode) > 0) {
                SetHomePageListView(str::EqI(mode, StrL("list")));
                if (MainWindow* win = FirstWindow()) {
                    AppShellInvalidate(win);
                }
                IntArg(req, 1, winIdx);
            } else {
                IntArg(req, 0, winIdx);
            }
            int exitCode = 0;
            Str res = HomeSelectionForWindowTemp(&exitCode, winIdx);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestHomeListRows: {
            int exitCode = 0;
            Str res = HomeListRowsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSidebarLayout: {
            int exitCode = 0;
            Str res = SidebarLayoutResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageInfoOverlay: {
            Str pathTwo = StringArg(req, 0);
            Str pathOne = StringArg(req, 1);
            if (len(pathTwo) == 0 || len(pathOne) == 0) {
                AppendError(req, StrL("TestPageInfoOverlay expects string pathTwoPages, string pathOnePage"));
                break;
            }
            int exitCode = 0;
            Str res = PageInfoOverlayResultTemp(pathTwo, pathOne, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageImages: {
            Str path = StringArg(req, 0);
            i32 pageNo = 1;
            if (len(path) == 0 || !IntArg(req, 1, pageNo)) {
                AppendError(req, StrL("TestPageImages expects string path, int pageNo"));
                break;
            }
            int exitCode = 0;
            Str res = PageImagesResultTemp(path, pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageLinks: {
            Str path = StringArg(req, 0);
            i32 pageNo = 1;
            if (len(path) == 0 || !IntArg(req, 1, pageNo)) {
                AppendError(req, StrL("TestPageLinks expects string path, int pageNo"));
                break;
            }
            // optional int x, y: also report the element at that page point
            i32 hitX = 0;
            i32 hitY = 0;
            bool hasHit = IntArg(req, 2, hitX) && IntArg(req, 3, hitY);
            PointF hit{(float)hitX, (float)hitY};
            int exitCode = 0;
            Str res = PageLinksResultTemp(path, pageNo, &exitCode, hasHit ? &hit : nullptr);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestImageRenderEdges: {
            Str path = StringArg(req, 0);
            i32 zoomPercent = 100;
            i32 clipKind = 0;
            if (len(path) == 0) {
                AppendError(req, StrL("TestImageRenderEdges expects string path [, int zoomPercent] [, int clipKind]"));
                break;
            }
            IntArg(req, 1, zoomPercent);
            IntArg(req, 2, clipKind);
            int exitCode = 0;
            Str res = ImageRenderEdgesResultTemp(path, zoomPercent, clipKind, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestImageResizeArrowKey: {
            Str imagePath = StringArg(req, 0);
            if (len(imagePath) == 0) {
                AppendError(req, StrL("TestImageResizeArrowKey expects string imagePath"));
                break;
            }
            int exitCode = 0;
            Str res = ImageResizeArrowKeyResultTemp(imagePath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestImageResizeEdges: {
            Str imagePath = StringArg(req, 0);
            i32 newW = 0;
            i32 newH = 0;
            if (len(imagePath) == 0 || !IntArg(req, 1, newW) || !IntArg(req, 2, newH)) {
                AppendError(req, StrL("TestImageResizeEdges expects string imagePath, int newW, int newH"));
                break;
            }
            int exitCode = 0;
            Str res = ImageResizeEdgesResultTemp(imagePath, newW, newH, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectionVars: {
            Str pattern = StringArg(req, 0);
            int exitCode = 0;
            Str res = SelectionVarsResultTemp(pattern, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCtrlDoubleClickWords: {
            int exitCode = 0;
            Str res = CtrlDoubleClickWordsResultTemp(StringArg(req, 0), StringArg(req, 1), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTranslateTip: {
            int exitCode = 0;
            Str res = TranslateTipTestResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRotatedTextMouseDrag: {
            Str word = StringArg(req, 0);
            if (len(word) == 0) {
                AppendError(req, StrL("TestRotatedTextMouseDrag expects string word"));
                break;
            }
            // 1: any text, not only rotated
            int anyText = 0;
            IntArg(req, 1, anyText);
            int exitCode = 0;
            Str res = RotatedTextMouseDragResultTemp(word, &exitCode, anyText != 0);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectionToolbar: {
            Str action = StringArg(req, 0);
            if (action) {
                int exitCode = 0;
                Str res = SelectionToolbarClickTemp(action, &exitCode);
                AppendTestResult(req, exitCode, res);
                break;
            }
            AppendTestResult(req, 0, SelectionToolbarLayoutDumpTemp());
            break;
        }

        case ControlCmd::TestChapterInfo: {
            int exitCode = 0;
            Str res = ChapterInfoResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestGoToLocation: {
            i32 chapter = 0;
            i32 page = 0;
            if (!IntArg(req, 0, chapter) || !IntArg(req, 1, page)) {
                AppendError(req, StrL("TestGoToLocation expects int chapter, int page"));
                break;
            }
            int exitCode = 0;
            Str res = GoToLocationResultTemp(chapter, page, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestTtsEngineCrash: {
            Str action = StringArg(req, 0);
            if (str::EqI(action, StrL("crash"))) {
                str::ReplaceWithCopy(&gSettings->readAloudVoiceId, StrL("test-voice"));
                if (!TtsTestEngineCrash()) {
                    AppendTestResult(req, 1, StrL("FAIL could not start the crashing thread"));
                    break;
                }
            }
            TempStr state = fmt("crashed=%d voice='%s'", (int)TtsEngineCrashed(), gSettings->readAloudVoiceId);
            AppendTestResult(req, 0, state);
            break;
        }

        case ControlCmd::TestTtsPumpOnSpeak: {
            TtsTestPumpOnNextSpeak();
            // mac sendMessage runs at once, so the close would be sent only
            // after speak returned. Queue it, then speak, and the pump runs it.
            if (str::Eq(StringArg(req, 0), StrL("close-during-speak"))) {
                MainWindow* win = FirstWindow();
                if (!win) {
                    AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                    break;
                }
                PostForWindow(win, TestPostCloseWindow, "TestWM_CLOSE");
                ExecuteCmd(win, CmdReadAloudFromTopPage);
            }
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::StopPerfLog:
            StopPerfLog();
            AppendTestResult(req, 0, StrL("OK"));
            break;

        case ControlCmd::TestImageOrientation: {
            Str pdfPath = StringArg(req, 0);
            i32 pageNo = 0;
            if (len(pdfPath) == 0 || !IntArg(req, 1, pageNo) || pageNo < 1) {
                AppendError(req, StrL("TestImageOrientation expects string pdfPath, int pageNo"));
                break;
            }
            int exitCode = 0;
            Str res = ImageOrientationResultTemp(pdfPath, pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCmykImageSave: {
            Str jpegPath = StringArg(req, 0);
            Str tiffPath = StringArg(req, 1);
            if (len(jpegPath) == 0 || len(tiffPath) == 0) {
                AppendError(req, StrL("TestCmykImageSave expects string jpegPath, string tiffPath"));
                break;
            }
            int exitCode = 0;
            Str res = CmykImageSaveResultTemp(jpegPath, tiffPath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRenderViewPrint: {
            Str path = StringArg(req, 0);
            if (len(path) == 0) {
                AppendError(req, StrL("TestRenderViewPrint expects string path"));
                break;
            }
            int exitCode = 0;
            Str res = PageRenderViewPrintResultTemp(path, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestImageReplace: {
            i32 pageNo = 0, imageIdx = 0;
            IntArg(req, 1, pageNo);
            IntArg(req, 2, imageIdx);
            AppendTestResult(req, 0,
                             TestImageReplace(FirstWindow(), StringArg(req, 0), pageNo, imageIdx, StringArg(req, 3)));
            break;
        }

        case ControlCmd::TestMeasurement: {
            i32 pageNo = 0, x = 0, y = 0;
            IntArg(req, 1, pageNo);
            IntArg(req, 2, x);
            IntArg(req, 3, y);
            MainWindow* win = FirstWindow();
            Str res = TestMeasurement(win, StringArg(req, 0), pageNo, PointF((float)x, (float)y), StringArg(req, 1),
                                      StringArg(req, 2));
            AppendTestResult(req, 0, res);
            break;
        }

        case ControlCmd::TestDpi: {
#if OS_WIN
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = DpiResultTemp(action, &exitCode);
            AppendTestResult(req, exitCode, res);
#else
            AppendTestResult(req, 1, StrL("NOTPORTED 71"));
#endif
            break;
        }

        case ControlCmd::TestSaveFileAs: {
            Str dstPath = StringArg(req, 0);
            if (len(dstPath) == 0) {
                AppendError(req, StrL("TestSaveFileAs expects string dstPath"));
                break;
            }
            int exitCode = 0;
            Str res = SaveFileAsResultTemp(dstPath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestScrollToLink: {
            i32 minDelta = 50;
            IntArg(req, 0, minDelta);
            // optional zoom in percent; -1 for Fit Page
            i32 zoom = 200;
            IntArg(req, 1, zoom);
            int exitCode = 0;
            Str res = ScrollToLinkResultTemp(minDelta, &exitCode, zoom == -1 ? kZoomFitPage : (float)zoom);
            AppendTestResult(req, exitCode, res);
            break;
        }

        default:
            // ng: orig answers the rest through SumatraTest.cpp and the win32
            // layout probes; neither is in this port (step 18)
            AppendTestResult(req, 1, fmt("NOTPORTED %d", (int)req->cmd));
            break;
    }
    req->done.Set();
}

void SnapshotRenderIdle(ControlRequest* req) {
    req->idleState = RenderIdleState::NotReady;
    req->idleInfo[0] = 0;
#if OS_WIN
    if (gIsStartup) {
        // LoadOnStartup applies -zoom after the first paint; a snapshot
        // during that window would see the default-zoom tiles as "done"
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("startup"));
        req->done.Set();
        return;
    }
#endif
    MainWindow* win = FirstWindow();
    if (!win || !win->IsDocLoaded()) {
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("no-doc"));
        req->done.Set();
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        // ebook / CHM / etc.: nothing in RenderCache to wait for
        req->idleState = RenderIdleState::Idle;
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("no-fixed"));
        req->done.Set();
        return;
    }
    // A posted invalidate has not drawn yet. Paint so missing tiles get
    // requested, then drain the ones that finished during that paint.
    AppShellInvalidate(win);
#if OS_WIN
    if (HWND hwnd = MainWindowHwnd(win)) {
        UpdateWindow(hwnd);
    }
#endif
    uitask::DrainQueue();
    // a drained task can swap the document (a background reload's finish),
    // which frees the DisplayModel taken above
    win = FirstWindow();
    dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("doc-changed"));
        req->done.Set();
        return;
    }

    float zoomV = dm->GetZoomVirtual(true);
    int pageNo = dm->FirstVisiblePageNo();
    if (pageNo < 1) {
        pageNo = 1;
    }
    float zoomR = dm->GetZoomReal(pageNo);
    int res = gRenderCache ? (int)gRenderCache->GetTileRes(dm, pageNo) : 0;
    Size vp = dm->GetViewPort().Size();
    Str whyNot;
    bool busy = gRenderCache && gRenderCache->IsBusyFor(dm);
    bool ready = false;
    // LoadDocument Relayouts before the canvas has a real size; fit zoom then
    // stays unset and no page is visible. That is not idle (issue-1203).
    if (dm->zoomReal < 0.01f || dm->GetCanvasSize().IsEmpty() || vp.IsEmpty()) {
        whyNot = StrL("no-layout");
    } else {
        ready = gRenderCache && !busy && gRenderCache->VisibleTargetTilesReady(dm, &whyNot);
    }
    if (busy) {
        whyNot = StrL("rendering");
    }
    if (win->scrollAnimActive) {
        whyNot = StrL("scrolling");
        ready = false;
    }
    // The test captures as soon as this returns. Present the ready frame into
    // each swapchain buffer; one present leaves PrintWindow on the previous one.
    if (ready) {
#if OS_WIN
        if (HWND hwnd = MainWindowHwnd(win)) {
            for (int i = 0; i < 3; i++) {
                AppShellInvalidate(win);
                UpdateWindow(hwnd);
            }
        }
#else
        AppShellInvalidate(win);
#endif
    }
    int nQ = gRenderCache ? gRenderCache->requestCount : -1;
    TempStr busyInfo = gRenderCache ? gRenderCache->BusyInfoTemp(dm) : str::DupTemp(StrL(""));
    str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)),
                fmt("zoomV=%.1f zoomR=%.3f res=%d vp=%dx%d ready=%d q=%d why=%s %s", zoomV, zoomR, res, vp.dx, vp.dy,
                    ready ? 1 : 0, nQ, whyNot, busyInfo));
    req->idleState = ready ? RenderIdleState::Idle : (gRenderCache ? RenderIdleState::Busy : RenderIdleState::NotReady);
    req->done.Set();
}

// A tab is still coming in, or startup has not finished opening the session.
static bool SessionRestorePending() {
#if OS_WIN
    if (gIsStartup) {
        return true;
    }
#endif
    if (len(gWindows) == 0) {
        return true;
    }
    for (MainWindow* win : gWindows) {
        if (!win) {
            continue;
        }
        for (WindowTab* tab : win->Tabs()) {
            if (!tab) {
                continue;
            }
            if (tab->loadState == WindowTab::LoadState::Loading ||
                tab->loadState == WindowTab::LoadState::LoadedPending) {
                return true;
            }
        }
    }
    return false;
}

void SnapshotSessionRestore(ControlRequest* req) {
    req->idleState = RenderIdleState::NotReady;
    req->idleInfo[0] = 0;
    if (SessionRestorePending()) {
#if OS_WIN
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), gIsStartup ? StrL("startup") : StrL("loading"));
#else
        str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("loading"));
#endif
        req->done.Set();
        return;
    }
    req->idleState = RenderIdleState::Idle;
    str::BufSet(Str(req->idleInfo, dimofi(req->idleInfo)), StrL("restored"));
    req->done.Set();
}

#if OS_WIN

#else
bool ReadExact(int fd, void* data, u32 n) {
    u8* d = (u8*)data;
    u32 total = 0;
    while (total < n) {
        ssize_t nRead = read(fd, d + total, n - total);
        if (nRead < 0 && errno == EINTR) {
            continue;
        }
        if (nRead <= 0) {
            return false;
        }
        total += (u32)nRead;
    }
    return true;
}

bool WriteExact(int fd, Str data) {
    int total = 0;
    while (total < data.len) {
        ssize_t nWritten = send(fd, data.s + total, (size_t)(data.len - total), MSG_NOSIGNAL);
        if (nWritten < 0 && errno == EINTR) {
            continue;
        }
        if (nWritten <= 0) {
            return false;
        }
        total += (int)nWritten;
    }
    return true;
}
#endif

static void RunControlOnUi(ControlRequest* req) {
    uitask::Post(MkFunc0<ControlRequest>(ExecuteControlRequest, req), "SumatraControl");
    req->done.Wait();
}

// One request. false closes the connection. *stop ends the listener thread
// (Quit), which otherwise blocks in ConnectNamedPipe through ASan shutdown.
// A failed write does not stop the listener, including a failed Quit.
static bool HandleControlRequest(ControlConn h, bool* stop) {
    *stop = false;
    ControlServeResult step = ServeControlRequest(h, RunControlOnUi);
    if (!step.hadRequest || !step.wrote) {
        return false;
    }
    if (step.isQuit) {
        *stop = true;
        return false;
    }
    return true;
}

bool ProcessControlConnection(ControlConn h) {
    for (;;) {
        bool stop = false;
        if (!HandleControlRequest(h, &stop)) {
            return stop;
        }
    }
}

#if OS_WIN

#else

// ng: off Windows the channel is a unix domain socket: <name> is its path, or,
// without a '/', /tmp/<name>.sock (cmd/dbg-control.ts does the same)
static TempStr ControlSocketPathTemp(Str pipeName) {
    if (str::IndexOfChar(pipeName, '/') >= 0) {
        return str::DupTemp(pipeName);
    }
    return fmt("/tmp/%s.sock", pipeName);
}

struct ControlThreadArg {
    Str pipeName;
};

void SumatraControlThread(ControlThreadArg* arg) {
    TempStr sockPath = ControlSocketPathTemp(arg->pipeName);
    str::FreePtr(&arg->pipeName);
    delete arg;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (len(sockPath) >= (int)sizeof(addr.sun_path)) {
        logf("control socket path is too long: '%s'\n", sockPath);
        return;
    }
    memcpy(addr.sun_path, sockPath.s, (size_t)len(sockPath));

    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener < 0) {
        logf("socket() failed for control socket, errno=%d\n", errno);
        return;
    }
    // a stale socket file from a run that did not clean up
    unlink(addr.sun_path);
    if (bind(listener, (sockaddr*)&addr, sizeof(addr)) != 0 || listen(listener, 4) != 0) {
        logf("bind() / listen() failed for control socket '%s', errno=%d\n", sockPath, errno);
        close(listener);
        return;
    }
    // The async client stays connected. Window messages use a second socket,
    // so the listener has to poll every connection instead of reading one
    // until it disconnects.
    constexpr int kMaxConns = 8;
    int conns[kMaxConns];
    int nConns = 0;
    bool stop = false;
    while (!stop) {
        pollfd fds[1 + kMaxConns];
        fds[0].fd = listener;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        for (int i = 0; i < nConns; i++) {
            fds[i + 1].fd = conns[i];
            fds[i + 1].events = POLLIN;
            fds[i + 1].revents = 0;
        }
        int pr = poll(fds, (nfds_t)(1 + nConns), -1);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            logf("poll() failed for control socket, errno=%d\n", errno);
            break;
        }
        // Only the connections present at poll() have readiness results.
        for (int i = nConns - 1; i >= 0 && !stop; i--) {
            short rev = fds[i + 1].revents;
            if ((rev & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) {
                continue;
            }
            bool quit = false;
            bool keep = (rev & POLLIN) != 0 && HandleControlRequest(conns[i], &quit);
            if (quit) {
                stop = true;
            }
            if (keep && !stop) {
                continue;
            }
            // The client reads the reply before it sees the close.
            shutdown(conns[i], SHUT_WR);
            close(conns[i]);
            nConns--;
            conns[i] = conns[nConns];
        }
        if (!stop && (fds[0].revents & POLLIN) != 0) {
            int conn = accept(listener, nullptr, nullptr);
            if (conn >= 0) {
                if (nConns < kMaxConns) {
                    conns[nConns++] = conn;
                } else {
                    close(conn);
                }
            } else if (errno != EINTR) {
                logf("accept() failed for control socket, errno=%d\n", errno);
                break;
            }
        }
    }
    for (int i = 0; i < nConns; i++) {
        shutdown(conns[i], SHUT_WR);
        close(conns[i]);
    }
    close(listener);
    unlink(addr.sun_path);
}
#endif

void StartSumatraControl(Str pipeName) {
    if (len(pipeName) == 0) {
        return;
    }
    logf("StartSumatraControl: pipe '%s'\n", pipeName);
    // a script cannot answer a system message box: it gets the port's own
    NativeMsgBoxSetEnabled(false);
    auto* arg = new ControlThreadArg{str::Dup(pipeName)};
    RunAsync(MkFunc0(SumatraControlThread, arg), StrL("SumatraControl"));
}

#else

// ng: no threads, so nothing to listen on
void StartSumatraControl(Str pipeName) {
    if (len(pipeName) > 0) {
        log(StrL("-dbg-control is not supported on this platform\n"));
    }
}

#endif
