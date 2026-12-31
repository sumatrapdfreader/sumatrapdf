/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/ByteReaderWriter.h"
#include "base/GuessFileType.h"

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
}

#include "gui/UIModels.h"
#include "gui/BrowserView.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "Annotation.h"
#include "ImageReader.h"
#include "ImageSaveCropResize.h"
#include "PdfCreator.h"
#include "PdfCad.h"
#include "DisplayModel.h"
#include "PdfSync.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "MainWindow.h"
#include "SumatraPDF.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "PagePosition.h"
#include "Selection.h"
#include "SearchAndDDE.h"
#include "ReadAloud.h"
#include "Translations.h"
#include "MarkdownModel.h"
#include "TableOfContents.h"
#include "Commands.h"
#include "Tabs.h"
#include "SumatraTest.h"
#include "SelectionTranslate.h"
#include "Accelerators.h"

#include "SumatraLog.h"

// Answers to -dbg-control test commands that orig and ng compute the same way.
// ng has no listener thread on wasm, so nothing calls them there.
#if !OS_WASM

// Headless synctex forward-search test for issue #5633. Loads the pdf, builds
// the synctex index (decompressing .synctex/.synctex.gz as needed) and runs a
// SourceToDoc query, returning a machine-readable result line.
TempStr SynctexResultTemp(Str pdfPath, Str srcPath, int line) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
    } else {
        Synchronizer* sync = nullptr;
        int err = Synchronizer::Create(pdfPath, engine, &sync);
        if (err != PDFSYNCERR_SUCCESS || !sync) {
            out.Append(fmt("ERROR sync-create-failed err=%d\n", err));
        } else {
            int page = 0;
            Vec<Rect> rects;
            int ret = sync->SourceToDoc(srcPath, line, 0, &page, rects);
            out.Append(fmt("ret=%d page=%d nrects=%d src=%s line=%d", ret, page, len(rects), srcPath, line));
            if (len(rects) > 0) {
                Rect r = rects[0];
                out.Append(fmt(" rect_x=%d rect_y=%d rect_dx=%d rect_dy=%d", r.x, r.y, r.dx, r.dy));
            }
            out.Append(StrL("\n"));
            delete sync;
        }
        SafeEngineRelease(&engine);
    }

    return ToStrTemp(out);
}

// Headless inverse-search test for issue #5702. Loads the pdf, creates a
// Synchronizer, and resolves (page, point) -> (srcfile, line, col) via
// DocToSource, returning a machine-readable result line.
TempStr InverseSearchResultTemp(Str pdfPath, int pageNo, int x, int y) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
    } else {
        Synchronizer* sync = nullptr;
        int err = Synchronizer::Create(pdfPath, engine, &sync);
        if (err != PDFSYNCERR_SUCCESS || !sync) {
            out.Append(fmt("ERROR sync-create-failed err=%d\n", err));
        } else {
            Str srcfilepath;
            int line = 0, col = 0;
            Point pt(x, y);
            int ret = sync->DocToSource(pageNo, pt, srcfilepath, &line, &col);
            if (ret != PDFSYNCERR_SUCCESS) {
                out.Append(fmt("ERROR doctosource-failed err=%d\n", ret));
            } else {
                out.Append(fmt("ret=%d srcfile=%s line=%d col=%d\n", ret, srcfilepath, line, col));
            }
            str::Free(srcfilepath);
            delete sync;
        }
        SafeEngineRelease(&engine);
    }

    return ToStrTemp(out);
}

// Headless case-insensitive text-search test for issue #5597. Loads the pdf,
// searches (case-insensitive) for the needle and writes the result -- the page
// it was found on (1-based) or NOTFOUND -- to the output file, then exits.
// Used by tests/issue-5597.ts; not meant for end users.
class TestPasswordUI : public PasswordUI {
    Str password;
    bool triedPassword = false;

  public:
    explicit TestPasswordUI(Str password) : password(password) {}

    Str GetPassword(Str /*path*/, u8* /*fileDigest*/, u8 /*decryptionKeyOut*/[32], bool* saveKey) override {
        *saveKey = false;
        if (triedPassword || len(password) == 0) {
            return {};
        }
        triedPassword = true;
        return str::Dup(password);
    }
};

TempStr SearchResultTemp(Str pdfPath, Str needle, Str password) {
    str::Builder out;
    TestPasswordUI pwdUI(password);
    EngineBase* engine = CreateEngineFromFile(pdfPath, password ? &pwdUI : nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
    } else {
        auto* ts = new TextSearch(engine);
        ts->SetDirection(TextSearch::Direction::Forward);
        ts->SetMatchCase(false);
        Vec<TextSel>* sel = ts->FindFirst(1, needle);
        if (sel && len(*sel) > 0) {
            out.Append(fmt("FOUND needle=%s page=%d\n", needle, (*sel)[0].pageNo));
        } else {
            out.Append(fmt("NOTFOUND needle=%s\n", needle));
        }
        delete ts;
        SafeEngineRelease(&engine);
    }

    return ToStrTemp(out);
}

// Headless search restricted to pages first..last (0 = unbounded). Reports
// every match page in the order found: document order, or reversed for a
// backward search. Used by tests/issue-5694.ts and tests/issue-6434.ts.
TempStr FindPageRangeResultTemp(Str pdfPath, Str needle, int first, int last, Str spec, int* exitCodeOut,
                                FindDirection dir) {
    str::Builder out;
    auto finish = [&](int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
        return finish(1);
    }
    bool backward = dir == FindDirection::Backward;
    auto* ts = new TextSearch(engine);
    ts->SetDirection(backward ? TextSearch::Direction::Backward : TextSearch::Direction::Forward);
    ts->SetMatchCase(false);
    Vec<bool> allowed;
    if (spec) {
        if (!ParseFindPageRange(spec, engine->PageCount(), allowed)) {
            VecReset(allowed);
        }
    } else if (first > 0 || last > 0) {
        int lo = first > 0 ? first : 1;
        int hi = last > 0 ? last : ts->nPages;
        if (lo > hi) {
            std::swap(lo, hi);
        }
        VecResize(allowed, ts->nPages);
        for (int page = 1; page <= ts->nPages; page++) {
            allowed[page - 1] = page >= lo && page <= hi;
        }
    }
    ts->SetAllowedPages(allowed);
    int n = 0;
    Vec<TextSel>* sel = ts->FindFirst(backward ? ts->RestrictLast() : ts->RestrictFirst(), needle);
    while (sel && len(*sel) > 0) {
        out.Append(fmt("page=%d\n", (*sel)[0].pageNo));
        n++;
        sel = ts->FindNext();
    }
    if (n == 0) {
        out.Append(fmt("NOTFOUND needle=%s first=%d last=%d\n", needle, first, last));
    }
    delete ts;
    SafeEngineRelease(&engine);
    return finish(0);
}

// walk the outline tree in document order, return the `target`-th (1-based) item
// that has a destination. `counter` tracks how many dests we've seen so far.
static int DecodeUtf8Rune(const u8* p, int n) {
    if (n == 2) {
        return ((p[0] & 0x1f) << 6) | (p[1] & 0x3f);
    }
    if (n == 3) {
        return ((p[0] & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
    }
    if (n == 4) {
        return ((p[0] & 0x07) << 18) | ((p[1] & 0x3f) << 12) | ((p[2] & 0x3f) << 6) | (p[3] & 0x3f);
    }
    return p[0];
}

// -extract-text: the page's text as hex, then each character's height and box,
// for tests (tests/issue-6348.ts, tests/issue-6500.ts)
void ExtractPageTextToStdout(EngineBase* engine, int pageNo) {
    PageText pageText = engine->ExtractPageText(pageNo);
    if (len(pageText.text) == 0) {
        return;
    }
    TempStr s = str::ReplaceTemp(Str(pageText.text.s), StrL("\n"), StrL("_"));
    printf("text on page %d: '", pageNo);
    // print characters as hex because I don't know what kind of locale-specific mangling
    // printf() might do
    int idx = 0;
    while (s.s[idx] != 0) {
        char c = s.s[idx++];
        printf("%02x ", (u8)c);
    }
    printf("'\n");
    // codepoint:height, same order as the text. tests/issue-6348.ts
    printf("boxh on page %d:", pageNo);
    const u8* p = (const u8*)pageText.text.s;
    const u8* end = p + pageText.text.len;
    for (int i = 0; i < pageText.nCodepoints && p < end; i++) {
        int n = utf8RuneLen(p);
        if (n < 1 || p + n > end) {
            break;
        }
        int cp = DecodeUtf8Rune(p, n);
        int dy = pageText.coords ? pageText.coords[i].dy : 0;
        printf(" %d:%d", cp, dy);
        p += n;
    }
    printf("\n");

    // codepoint:x,y,dx, same order as the text. tests/issue-6500.ts
    // one write: log lines printed meanwhile would otherwise split it
    str::Builder boxes;
    boxes.Append(fmt("boxes on page %d:", pageNo));
    p = (const u8*)pageText.text.s;
    for (int i = 0; i < pageText.nCodepoints && p < end; i++) {
        int n = utf8RuneLen(p);
        if (n < 1 || p + n > end) {
            break;
        }
        int cp = DecodeUtf8Rune(p, n);
        Rect r = pageText.coords ? pageText.coords[i] : Rect{};
        boxes.Append(fmt(" %d:%d,%d,%d", cp, r.x, r.y, r.dx));
        p += n;
    }
    boxes.AppendChar('\n');
    fflush(stdout);
    Str boxesStr = ToStr(boxes);
    fwrite(boxesStr.s, 1, len(boxesStr), stdout);
    fflush(stdout);
    FreePageText(&pageText);
}

IPageDestination* NthDestInToc(TocItem* item, int target, int& counter) {
    for (; item; item = item->next) {
        if (item->dest) {
            counter++;
            if (counter == target) {
                return item->dest;
            }
        }
        IPageDestination* d = NthDestInToc(item->child, target, counter);
        if (d) {
            return d;
        }
    }
    return nullptr;
}

TocItem* NthTocItemWithDest(TocItem* item, int target, int& counter) {
    for (; item; item = item->next) {
        if (item->dest) {
            counter++;
            if (counter == target) {
                return item;
            }
        }
        TocItem* found = NthTocItemWithDest(item->child, target, counter);
        if (found) {
            return found;
        }
    }
    return nullptr;
}

// Headless test for PDF destination zoom resolution (issue #5537). Resolves the
// <no>-th (1-based) outline destination and returns "page=P zoom=Z". zoom is in
// SumatraPDF units (1.0 == 100%); zoom=0 means "retain current zoom" (what /XYZ
// ... 0 must map to). Used by tests/issue-5537.ts.
TempStr DestResultTemp(Str pdfPath, int destNo) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
    } else {
        TocTree* toc = engine->GetToc();
        IPageDestination* dest = nullptr;
        if (toc && toc->root) {
            int counter = 0;
            dest = NthDestInToc(toc->root, destNo, counter);
        }
        if (dest) {
            out.Append(fmt("dest=%d page=%d zoom=%g\n", destNo, PageDestGetPageNo(dest), dest->GetZoom()));
        } else {
            out.Append(fmt("dest=%d NODEST\n", destNo));
        }
        SafeEngineRelease(&engine);
    }

    return ToStrTemp(out);
}

// Headless test for remote named-destination resolution (issue #5642). Loads the
// pdf and resolves <name> -- which may carry mupdf's "nameddest=" prefix, as a
// remote GoToR link's name does -- the same way LinkHandler::LaunchFile does
// (CleanRemoteDestNameInPlace + GetNamedDest), returning the resolved page.
// Used by tests/issue-5642.ts.
TempStr NamedDestResultTemp(Str pdfPath, Str destName) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        out.Append(fmt("ERROR engine-create-failed pdf=%s\n", pdfPath));
    } else {
        Str name = destName;
        CleanRemoteDestNameInPlace(name);
        IPageDestination* dest = engine->GetNamedDest(name);
        if (dest) {
            out.Append(fmt("name=%s page=%d\n", destName, PageDestGetPageNo(dest)));
        } else {
            out.Append(fmt("name=%s NOTFOUND\n", destName));
        }
        SafeEngineRelease(&engine);
    }

    return ToStrTemp(out);
}

// Regression test for issue #5718: opening the context menu over text used to
// corrupt an existing selection because ReadAloudCanReadFromCursor() (called
// while building the menu) mutated the live TextSelection's start glyph. As a
// result "Copy Selection" copied from the old selection end to the cursor
// instead of the selected text. Operates on the document loaded into the first
// window (passed on the command line), so it exercises the real menu code path.
TempStr ContextMenuSelectionResultTemp(Str word1, Str word2, Str cursorWord, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(word1) || str::IsEmptyOrWhiteSpace(word2) || str::IsEmptyOrWhiteSpace(cursorWord)) {
        return fail(StrL("ERROR missing word1, word2 or cursorWord"));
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
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0, xc = 0, yc = 0;
    if (!FindWordCenter(engine, pageNo, word1, &x1, &y1)) {
        return fail(StrL("ERROR word1-not-found"));
    }
    if (!FindWordCenter(engine, pageNo, word2, &x2, &y2)) {
        return fail(StrL("ERROR word2-not-found"));
    }
    if (!FindWordCenter(engine, pageNo, cursorWord, &xc, &yc)) {
        return fail(StrL("ERROR cursorWord-not-found"));
    }

    // build a text selection spanning word1..word2, like a left-drag would
    dm->textSelection->StartAt(pageNo, x1, y1);
    dm->textSelection->SelectUpTo(pageNo, x2, y2);
    WindowTab* tab = win->CurrentTab();
    DeleteOldSelectionInfo(win);
    tab->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    win->showSelection = tab->selectionOnPage != nullptr;

    bool isTextOnly = false;
    TempStr original = GetSelectedTextTemp(tab, StrL(" "), isTextOnly);
    if (len(original) == 0) {
        return fail(StrL("ERROR empty-selection"));
    }
    original = str::DupTemp(original);

    // simulate opening the context menu over cursorWord: this is the read-only
    // check the menu performs; it must not change the selection
    Point screenPt = dm->CvtToScreen(pageNo, PointF((float)xc, (float)yc));
    ReadAloudCanReadFromCursor(dm, screenPt);

    TempStr after = GetSelectedTextTemp(tab, StrL(" "), isTextOnly);
    bool ok = str::Eq(original, after);
    if (ok) {
        out.Append(fmt("OK selected=%s\n", original));
    } else {
        out.Append(fmt("FAIL original=%s after=%s\n", original, after));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

// find the [start, end) glyph range of the first occurrence of `word` on a page
static bool FindWordGlyphRange(EngineBase* engine, int pageNo, Str word, int* startOut, int* endOut) {
    if (!engine || len(word) == 0 || !startOut || !endOut) {
        return false;
    }
    int textLen = 0;
    Str text = engine->GetTextForPage(pageNo, &textLen);
    if (len(text) == 0) {
        return false;
    }
    int wordLen = Utf8CodepointCount(word);
    if (wordLen <= 0) {
        return false;
    }
    for (int i = 0; i <= textLen - wordLen; i++) {
        if (str::Eq(Utf8SliceByCodepoints(text, i, wordLen), word)) {
            *startOut = i;
            *endOut = i + wordLen;
            return true;
        }
    }
    return false;
}

// Regression test for the find-results crash/assert: picking a match from the
// floating results list (GoToFindMatch) used to call SetLastResult() before
// ShowSearchResult(). SetLastResult()->SetText() clears textSearch->result
// whenever the matched text differs from the typed search text (e.g. a
// case-insensitive find where "the" matches "The"), so ShowSearchResult() then
// got an empty result (len(*result) == 0), tripped a ReportIf, and failed to
// navigate to the match. Operates on the document loaded into the first window.
// `word` is the (case-different) matched text in the document and `typed` is
// the lowercase search text the user typed. Since issue #5737 find no longer
// sets a text selection (matches are highlighted by PaintAllFindMatches), so we
// verify navigation: the picked match becomes textSearch's current position and
// is scrolled into view.
TempStr GoToFindMatchResultTemp(Str word, Str typed, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(word) || str::IsEmptyOrWhiteSpace(typed)) {
        return fail(StrL("ERROR missing word or typed"));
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
    // locate `word` on whichever page holds it (the test PDF puts it on a later
    // page so the initial view doesn't already show it -- navigating to it is
    // then observable)
    int pageNo = 0;
    int startGlyph = 0, endGlyph = 0;
    for (int p = 1; p <= engine->PageCount(); p++) {
        if (FindWordGlyphRange(engine, p, word, &startGlyph, &endGlyph)) {
            pageNo = p;
            break;
        }
    }
    if (pageNo == 0) {
        return fail(StrL("ERROR word-not-found"));
    }

    // mimic a prior find: the typed (lowercase) text becomes textSearch's
    // lastText, so SetLastResult() inside GoToFindMatch() sees a text change
    dm->textSearch->SetText(typed);

    // make sure the match isn't already on screen, so navigating to it is
    // observable: scroll back to the first page and clear any selection
    win->ctrl->GoToPage(1, false);
    DeleteOldSelectionInfo(win, true);

    GoToFindMatch(win, pageNo, startGlyph, pageNo, endGlyph);

    // Find no longer creates a text selection (issue #5737): all matches,
    // including the active one, are highlighted by PaintAllFindMatches instead.
    // The regression we guard is that GoToFindMatch *navigates* to the picked
    // match and records it as textSearch's current result position (which Find
    // Next/Prev and the n/m counter continue from). The old bug cleared the
    // result before ShowSearchResult ran, so it never scrolled to the match.
    // Verify both: the match was recorded as the current position (start/end
    // glyph range maps back to `word`), and it was scrolled into the viewport.
    TextSearch* ts = dm->textSearch;
    int curPage = ts->startPage;
    int curStart = ts->startGlyph;
    int curEnd = ts->endGlyph;

    TempStr matched;
    Rect* coords = nullptr;
    int pageTextLen = 0;
    Str pageTxt = engine->GetTextForPage(pageNo, &pageTextLen, &coords);
    if (pageTxt && coords && curPage == pageNo && curStart >= 0 && curEnd <= pageTextLen && curStart < curEnd) {
        matched = Utf8SliceByCodepoints(pageTxt, curStart, curEnd - curStart);
    }

    // is the match rect actually within the visible viewport now? (mirrors
    // DisplayModel::ScrollScreenToRect's own visibility test)
    bool visible = false;
    if (coords && curPage == pageNo && curStart >= 0 && curEnd <= pageTextLen && curStart < curEnd) {
        Rect pr = coords[curStart];
        for (int i = curStart + 1; i < curEnd; i++) {
            pr = pr.Union(coords[i]);
        }
        Rect sr = dm->CvtToScreen(pageNo, ToRectF(pr));
        Rect vp = Rect(Point(), dm->viewPort.Size());
        visible = !vp.Intersect(sr).IsEmpty();
    }

    // PaintAllFindMatches only paints a match in the selection color (rather
    // than as one of the plain matches) while textSearch->result is populated,
    // so an empty result here means the match we navigated to doesn't read as
    // the current one - and with the find UI closed isn't highlighted at all
    // (issue #5889). SetLastResult()->SetText() drops it exactly when the
    // document text differs from what was typed, which is this test's case.
    bool hasResult = len(ts->result) > 0;

    bool matchOk = (curPage == pageNo) && (curStart == startGlyph) && (curEnd == endGlyph) && str::Eq(matched, word);
    // Layout can finish during the jump and restore the old scroll.
    if (matchOk && hasResult && !visible) {
        return fail(StrL("NOTREADY no-layout"));
    }
    bool ok = matchOk && visible && hasResult;
    if (ok) {
        out.Append(fmt("OK match=%s page=%d visible=1 highlighted=1\n", matched, pageNo));
    } else {
        out.Append(fmt("FAIL expected=%s match=%s page=%d visible=%d highlighted=%d\n", word,
                       matched ? matched : StrL("(none)"), pageNo, visible ? 1 : 0, hasResult ? 1 : 0));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

static Rect FirstPageWordBounds(DisplayModel* dm, Str word) {
    Rect* coords = nullptr;
    int textLen = 0;
    Str text = dm->GetEngine()->GetTextForPage(1, &textLen, &coords);
    int n = Utf8CodepointCount(word);
    if (len(text) == 0 || !coords || n == 0) {
        return {};
    }
    for (int i = 0; i + n <= textLen; i++) {
        if (!str::Eq(Utf8SliceByCodepoints(text, i, n), word)) {
            continue;
        }
        Rect box;
        for (int k = i; k < i + n; k++) {
            box = box.IsEmpty() ? coords[k] : box.Union(coords[k]);
        }
        return box;
    }
    return {};
}

// Simulates Ctrl+drag around a word or at explicit page coordinates.
TempStr DrawRectSelectionResultTemp(Str word, int* exitCodeOut) {
    auto finish = [&](Str msg, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return str::DupTemp(msg);
    };
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return finish(StrL("NOTREADY no-doc"), 1);
    }
    const int pageNo = 1;
    Rect bounds{};
    if (!str::IsNull(str::Parse(word, "rect %d %d %d %d%$", &bounds.x, &bounds.y, &bounds.dx, &bounds.dy))) {
        bounds = dm->CvtToScreen(pageNo, ToRectF(bounds));
    } else {
        Rect box = FirstPageWordBounds(dm, word);
        if (box.IsEmpty()) {
            return finish(StrL("ERROR word-not-found"), 1);
        }
        bounds = dm->CvtToScreen(pageNo, ToRectF(box));
        bounds.Inflate(2, 2);
    }
#if defined(SUMATRA_NG)
    OnSelectionStart(win, bounds.x, bounds.y, true);
#else
    OnSelectionStart(win, bounds.x, bounds.y, 0, true);
#endif
    OnSelectionStop(win, bounds.Right(), bounds.Bottom(), false);
    win->mouseAction = MouseAction::None;
    if (!IsDrawnRectSelection(win)) {
        return finish(StrL("ERROR not-drawn-rect"), 1);
    }
    return finish(StrL("OK"), 0);
}

bool FindWordCenter(EngineBase* engine, int pageNo, Str word, double* xOut, double* yOut) {
    if (!engine || len(word) == 0 || !xOut || !yOut) {
        return false;
    }
    Rect* coords = nullptr;
    int textLen = 0;
    Str text = engine->GetTextForPage(pageNo, &textLen, &coords);
    if (len(text) == 0) {
        return false;
    }
    int wordLen = Utf8CodepointCount(word);
    if (wordLen <= 0) {
        return false;
    }
    for (int i = 0; i <= textLen - wordLen; i++) {
        if (!str::Eq(Utf8SliceByCodepoints(text, i, wordLen), word)) {
            continue;
        }
        int mid = i + (wordLen / 2);
        int midByte = Utf8CodepointToByteIndex(text, mid);
        for (; mid < textLen && !coords[mid].x && !coords[mid].dx; mid++) {
            int nextByte = midByte;
            if (Utf8CodepointNext(text, nextByte) == '\n') {
                return false;
            }
            midByte = nextByte;
        }
        if (mid >= textLen) {
            return false;
        }
        *xOut = coords[mid].x + (coords[mid].dx / 2.0);
        *yOut = coords[mid].y + (coords[mid].dy / 2.0);
        return true;
    }
    return false;
}

// Zoom to startZoomPerc, then follow the destNo-th outline destination the way
// a bookmark click does, and report the zoom on both sides of it. That is what
// IgnoreDestinationZoom decides: whether the destination's zoom wins or the
// zoom the reader is at is kept (discussion #5938). With destNo == 0 nothing is
// followed, so the caller can zoom and read back the zoom around a navigation
// it drives itself (a real click in the Bookmarks sidebar).
// Used by tests/issue-5938.ts.
TempStr DestZoomNavResultTemp(int destNo, int startZoomPerc, int* exitCodeOut) {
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
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return fail(StrL("NOTREADY not-fixed"), 2);
    }
    IPageDestination* dest = nullptr;
    if (destNo > 0) {
        EngineBase* engine = dm->GetEngine();
        TocTree* toc = engine ? engine->GetToc() : nullptr;
        if (!toc || !toc->root) {
            return fail(StrL("ERROR no-toc"));
        }
        int counter = 0;
        dest = NthDestInToc(toc->root, destNo, counter);
        if (!dest) {
            return fail(fmt("ERROR no-dest destNo=%d", destNo));
        }
    }

    if (startZoomPerc > 0) {
        dm->SetZoomVirtual((float)startZoomPerc, nullptr);
    }
    float zoomBefore = dm->GetZoomVirtual();
    if (dest) {
        win->ctrl->HandleLink(dest, win->linkHandler);
    }
    float zoomAfter = dm->GetZoomVirtual();

    out.Append(fmt("OK dest=%d destZoom=%g page=%d landed=%d zoomBefore=%g zoomAfter=%g ignore=%d\n", destNo,
                   dest ? dest->GetZoom() : 0.f, dest ? PageDestGetPageNo(dest) : 0, dm->CurrentPageNo(), zoomBefore,
                   zoomAfter, gSettings->ignoreDestinationZoom ? 1 : 0));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Drives the real deferred TOC-click path (GoToTocItem, unlike
// TocNavigateResultTemp() doesn't pre-resolve the dest); poll chapterInfo()
// for the "NAVIGATING" result to land. Used by tests/ad-hoc-chapters.ts.
TempStr TocSidebarNavResultTemp(int destNo, int* exitCodeOut) {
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
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    EngineBase* engine = win->AsFixed() ? win->AsFixed()->GetEngine() : nullptr;
    TocTree* toc = engine ? engine->GetToc() : nullptr;
    if (!toc || !toc->root) {
        return fail(StrL("ERROR no-toc"));
    }
    int counter = 0;
    TocItem* item = NthTocItemWithDest(toc->root, destNo, counter);
    if (!item) {
        return fail(fmt("ERROR no-dest destNo=%d", destNo));
    }

    GoToTocItem(win, item);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    out.Append(fmt("NAVIGATING dest=%d\n", destNo));
    return ToStrTemp(out);
}

// With destNo > 0, start navigation to that Markdown TOC item through the real
// deferred TOC path. With destNo == 0, report whether WebView has reached the
// requested vertical scroll position. Used by tests/issue-5842.ts.
TempStr MarkdownTocNavigateResultTemp(int destNo, int minScrollY, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }
    MarkdownModel* mm = win->ctrl ? win->ctrl->AsMarkdown() : nullptr;
    if (!mm || !mm->docView) {
        return finish(StrL("NOTREADY no-markdown-webview"), 2);
    }

    if (destNo > 0) {
        TocTree* toc = mm->GetToc();
        int counter = 0;
        TocItem* item = toc && toc->root ? NthTocItemWithDest(toc->root, destNo, counter) : nullptr;
        if (!item) {
            // headings are filled in on a background thread; the files-only
            // stub TOC is installed first, so dest 3 may not exist yet
            return finish(fmt("NOTREADY no-dest destNo=%d", destNo), 2);
        }
        GoToTocItem(win, item);
        return finish(fmt("NAVIGATING dest=%d name=%s", destNo, item->dest->GetName()), 0);
    }

    Point pos = BrowserViewGetScrollPos(mm->docView);
    if (pos.y < minScrollY) {
        return finish(fmt("NOTREADY scrollY=%d min=%d", pos.y, minScrollY), 2);
    }
    return finish(fmt("OK scrollX=%d scrollY=%d", pos.x, pos.y), 0);
}

// Click a link in the currently shown markdown/html document: `href` is the url
// WebView2 would report for it (relative to the document, or the full virtual
// host url), and this goes through the same MarkdownModel::OnBeforeNavigate()
// the browser calls. Reports whether the view would navigate to it, then lists
// the tabs of every window so a test can see what got opened where.
// With follow == false nothing is clicked and only the tabs are listed: opening
// a linked document runs from a uitask, so its result has to be read back in a
// later request, by which time the current tab may no longer be the markdown one.
// Used by tests/issue-5924.ts.
TempStr MarkdownFollowLinkResultTemp(Str href, bool follow, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }

    int navigate = -1;
    if (follow) {
        MarkdownModel* mm = win->ctrl ? win->ctrl->AsMarkdown() : nullptr;
        if (!mm) {
            return finish(StrL("NOTREADY no-markdown"), 2);
        }
        if (len(href) == 0) {
            return finish(StrL("ERROR no-href"), 1);
        }
        navigate = mm->OnBeforeNavigate(href, false) ? 1 : 0;
    }
    out.Append(fmt("OK navigate=%d\n", navigate));
    for (int i = 0; i < len(gWindows); i++) {
        MainWindow* w = gWindows[i];
        for (WindowTab* tab : w->Tabs()) {
            int isCurrent = IsCurrentTab(w, tab) ? 1 : 0;
            int pageNo = tab->ctrl ? tab->ctrl->CurrentPageNo() : 0;
            out.Append(fmt("tab win=%d current=%d pageNo=%d file=%s\n", i, isCurrent, pageNo, tab->filePath));
        }
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Urls the current markdown document's browser view was served, one per line,
// so a test can see what the page loaded. Used by tests/issue-6380.ts.
TempStr MarkdownServedResultTemp(int* exitCodeOut) {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    MarkdownModel* mm = win && win->ctrl ? win->ctrl->AsMarkdown() : nullptr;
    if (exitCodeOut) {
        *exitCodeOut = mm ? 0 : 2;
    }
    if (!mm) {
        return str::DupTemp(StrL("NOTREADY no-markdown\n"));
    }
    if (mm->readSource) {
        int page = mm->CurrentPageNo();
        Str url = mm->ScrollUrlForPageTemp(page);
        StrVec urls;
        mm->GetCachedUrls(urls);
        ScopedMutex scope(&mm->docAccess);
        int figures = 0;
        for (Str u : urls) {
            if (str::EndsWith(u, StrL(".png")) && str::StartsWith(mm->GetCachedData(u), StrL("\x89PNG"))) {
                figures++;
            }
        }
        Str content = mm->GetCachedData(url);
        return fmt("page=%d/%d figures=%d\n%s", page, mm->PageCount(), figures, content);
    }
    StrVec urls;
    mm->GetCachedUrls(urls);
    str::Builder out;
    out.Append(StrL("OK\n"));
    for (Str url : urls) {
        out.Append(fmt("%s\n", url));
    }
    return ToStrTemp(out);
}

static void AppendTocItems(str::Builder& out, TocItem* item, int depth = 0) {
    for (; item; item = item->next) {
        if (item->title) {
            for (int i = 0; i < depth; i++) {
                out.Append(StrL("  "));
            }
            out.Append(fmt("%s|page=%d\n", item->title, item->pageNo));
        }
        AppendTocItems(out, item->child, depth + 1);
    }
}

static TocItem* FindTocItemByTitle(TocItem* item, Str title) {
    for (; item; item = item->next) {
        if (item->title && str::Eq(item->title, title)) {
            return item;
        }
        if (TocItem* found = FindTocItemByTitle(item->child, title)) {
            return found;
        }
    }
    return nullptr;
}

// Runs the bookmarks pane's command cmdName (CmdIndentPdfBookmark, ...) on the
// bookmark titled title in the open PDF, as its context menu does. Returns the
// bookmarks after it, in GetTocResultTemp's format. Used by
// tests/pdf-bookmark-indent.ts
TempStr TocEditBookmarkResultTemp(Str title, Str cmdName, int* exitCodeOut) {
    *exitCodeOut = 1;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    TocTree* toc = engine ? engine->GetToc() : nullptr;
    if (!toc || !toc->root) {
        return str::DupTemp(StrL("ERROR no-toc"));
    }
    int cmd = GetCommandIdByName(cmdName);
    TocItem* item = FindTocItemByTitle(toc->root->child, title);
    if (!item || !IsPdfBookmarkCommand(cmd)) {
        return fmt("ERROR no bookmark '%s' or command '%s'", title, cmdName);
    }
    str::Builder out;
    if (CanEditPdfBookmark(win, item, cmd)) {
        RunPdfBookmarkCommand(win, item, cmd);
    } else {
        out.Append(StrL("not-applicable\n"));
    }
    toc = engine->GetToc();
    if (toc && toc->root) {
        AppendTocItems(out, toc->root->child);
    }
    *exitCodeOut = 0;
    return ToStrTemp(out);
}

// Headless test for document TOC (e.g. ComicInfo.xml bookmarks in CBZ). Returns
// one line per TOC entry: "title|page=N", indented two spaces per nesting
// level. Used by tests/issue-1201.ts and tests/issue-5317.ts.
TempStr GetTocResultTemp(Str path, int* exitCodeOut) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR engine-create-failed path=%s\n", path));
    } else {
        TocTree* toc = engine->GetToc();
        if (!toc || !toc->root || !toc->root->child) {
            if (exitCodeOut) {
                *exitCodeOut = 1;
            }
            out.Append(StrL("ERROR no-toc\n"));
        } else {
            if (exitCodeOut) {
                *exitCodeOut = 0;
            }
            AppendTocItems(out, toc->root->child);
        }
        SafeEngineRelease(&engine);
    }
    return ToStrTemp(out);
}

// Moves tab tabIdx of window srcWin to window dstWin (-1: a new one), as a
// drag out of the strip does; tabIdx < 0 only lists. Returns one line per tab:
// "win=<i> tab=<j> ctrl=<0|1> dirty=<0|1> path=<path>", dirty when the tab has
// unsaved annotations (tests/issue-6481.ts, tests/tab-drag-to-window.ts).
TempStr MigrateTabResultTemp(int srcWin, int tabIdx, int dstWin, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (tabIdx >= 0) {
        MainWindow* src = srcWin >= 0 && srcWin < len(gWindows) ? gWindows[srcWin] : nullptr;
        MainWindow* dst = dstWin >= 0 && dstWin < len(gWindows) ? gWindows[dstWin] : nullptr;
        WindowTab* tab = src && tabIdx < src->TabCount() ? src->GetTab(tabIdx) : nullptr;
        if (!tab || (dstWin >= 0 && !dst)) {
            return str::DupTemp(StrL("ERROR bad-args\n"));
        }
        MaybeMigrateTab(tab, dst);
    }
    str::Builder out;
    for (int i = 0; i < len(gWindows); i++) {
        MainWindow* win = gWindows[i];
        for (int j = 0; j < win->TabCount(); j++) {
            WindowTab* t = win->GetTab(j);
            int dirty = t->ctrl && EngineHasUnsavedAnnotations(t->GetEngine()) ? 1 : 0;
            out.Append(fmt("win=%d tab=%d ctrl=%d dirty=%d path=%s\n", i, j, t->ctrl ? 1 : 0, dirty, t->filePath));
        }
    }
    *exitCodeOut = 0;
    return ToStrTemp(out);
}

// Headless test for page image elements. Returns one line per image:
// "image rect=<x>,<y>,<dx>,<dy>". Used by tests/issue-6441.ts.
TempStr PageImagesResultTemp(Str path, int pageNo, int* exitCodeOut) {
    *exitCodeOut = 1;
    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        return fmt("ERROR engine-create-failed path=%s\n", path);
    }
    if (!engine->BenchLoadPage(pageNo)) {
        SafeEngineRelease(&engine);
        return fmt("ERROR page-load-failed page=%d\n", pageNo);
    }

    str::Builder out;
    Vec<IPageElement*> els = engine->GetElements(pageNo);
    for (IPageElement* el : els) {
        if (!el || !el->Is(kindPageElementImage)) {
            continue;
        }
        RectF r = el->GetRect();
        out.Append(fmt("image rect=%g,%g,%g,%g\n", r.x, r.y, r.dx, r.dy));
    }
    *exitCodeOut = 0;
    SafeEngineRelease(&engine);
    return ToStrTemp(out);
}

// Headless test for page link elements. Returns one line per link:
// "kind=<kind> value=<value>". With hit, also "hit=<kind>" for the element at
// that page point, "hit=none" if there is none (tests/issue-6472.ts).
// Used by tests/ad-hoc-md-links.ts.
TempStr PageLinksResultTemp(Str path, int pageNo, int* exitCodeOut, const PointF* hit) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR engine-create-failed path=%s\n", path));
        return ToStrTemp(out);
    }

    if (!engine->BenchLoadPage(pageNo)) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR page-load-failed page=%d\n", pageNo));
        SafeEngineRelease(&engine);
        return ToStrTemp(out);
    }

    int nLinks = 0;
    Vec<IPageElement*> els = engine->GetElements(pageNo);
    for (IPageElement* el : els) {
        if (!el || !el->Is(kindPageElementDest)) {
            continue;
        }
        IPageDestination* dest = el->AsLink();
        if (!dest) {
            continue;
        }
        nLinks++;
        Str value = dest->GetValue();
        TempStr valueShown = str::ReplaceTemp(value, StrL("\r\n"), StrL("|"));
        valueShown = str::ReplaceTemp(valueShown, StrL("\n"), StrL("|"));
        if (dest->GetKind() == kindDestinationLaunchEmbedded) {
            Str data = EngineMupdfLoadEmbedded(engine, (PageDestination*)dest);
            valueShown = fmt("%s size=%d", valueShown, len(data));
            str::Free(data);
        }
        if (dest->GetKind() == kindDestinationJsMenu) {
            // what picking each item does: url:<url>, page:<n> or -
            auto* menu = (PageDestinationJsMenu*)dest;
            str::Builder actions;
            for (int i = 0; i < len(menu->items); i++) {
                JsMenuAction action = GetJsMenuAction(menu, i);
                if (i > 0) {
                    actions.AppendChar(';');
                }
                if (len(action.url) > 0) {
                    actions.Append(fmt("url:%s", action.url));
                } else if (action.pageNo > 0) {
                    actions.Append(fmt("page:%d", action.pageNo));
                } else {
                    actions.AppendChar('-');
                }
            }
            valueShown = fmt("%s actions=%s", valueShown, ToStr(actions));
            if (len(menu->levels) > 0) {
                // submenu depth of each item: levels=0,1,0
                str::Builder levels;
                for (int i = 0; i < len(menu->levels); i++) {
                    levels.Append(fmt(i > 0 ? ",%d" : "%d", menu->levels[i]));
                }
                valueShown = fmt("%s levels=%s", valueShown, ToStr(levels));
            }
        }
        RectF src = el->GetRect();
        RectF destRc = dest->GetRect();
        out.Append(fmt("kind=%s page=%d src=%g,%g,%g,%g dest=%g,%g,%g,%g value=%s\n", Str(dest->GetKind()),
                       PageDestGetPageNo(dest), src.x, src.y, src.dx, src.dy, destRc.x, destRc.y, destRc.dx, destRc.dy,
                       valueShown));
    }
    if (hit) {
        IPageElement* el = engine->GetElementAtPos(pageNo, *hit);
        out.Append(fmt("hit=%s\n", el ? Str(el->GetKind()) : StrL("none")));
    }
    if (nLinks == 0) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR no-links page=%d\n", pageNo));
    } else if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    SafeEngineRelease(&engine);
    return ToStrTemp(out);
}

// Hover-tip strings for annotation comments on a page (issue #5329).
// Newlines in a tip are reported as "|".
TempStr PageCommentsResultTemp(Str path, int pageNo, int* exitCodeOut) {
    str::Builder out;
    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR engine-create-failed path=%s\n", path));
        return ToStrTemp(out);
    }

    if (!engine->BenchLoadPage(pageNo)) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR page-load-failed page=%d\n", pageNo));
        SafeEngineRelease(&engine);
        return ToStrTemp(out);
    }

    int nComments = 0;
    Vec<IPageElement*> els = engine->GetElements(pageNo);
    for (IPageElement* el : els) {
        if (!el || !el->Is(kindPageElementComment)) {
            continue;
        }
        Str value = el->GetValue();
        TempStr flat = str::ReplaceTemp(value, StrL("\n"), StrL("|"));
        nComments++;
        out.Append(fmt("comment=%s\n", flat));
    }
    if (nComments == 0) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(fmt("ERROR no-comments page=%d\n", pageNo));
    } else if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    SafeEngineRelease(&engine);
    return ToStrTemp(out);
}

int CountNonWhitePixels(Pixmap* bmp) {
    if (!bmp || !bmp->data) {
        return 0;
    }
    int bpp = PixmapBytesPerPixel(bmp->format);
    if (bpp < 3) {
        return 0;
    }
    int n = 0;
    for (int y = 0; y < bmp->height; y++) {
        const u8* row = bmp->data + ((size_t)y * (size_t)bmp->stride);
        for (int x = 0; x < bmp->width; x++) {
            const u8* px = row + ((size_t)x * bpp);
            int r, g, b;
            if (bmp->format == PixmapFormat::RGBA8) {
                r = px[0];
                g = px[1];
                b = px[2];
            } else {
                b = px[0];
                g = px[1];
                r = px[2];
            }
            if (r < 250 || g < 250 || b < 250) {
                n++;
            }
        }
    }
    return n;
}

// SHA-1 thumbprints and drop-down labels of CurrentUser\MY certs that can
// sign, one pair per cert. Used to check the store enumeration for #5965.
TempStr ListSigningCertsResultTemp(int* exitCodeOut) {
    StrVec thumbs;
    StrVec labels;
    ListWindowsSigningCertificates(thumbs, labels);
    str::Builder out;
    out.Append(fmt("n=%d\n", len(thumbs)));
    for (int i = 0; i < len(thumbs); i++) {
        out.Append(fmt("thumb=%s\nlabel=%s\n", thumbs[i], labels[i]));
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Sign pdfPath with a Windows-store cert (thumbprint) or a .pfx (certPath +
// password), write destPath, and report ok=1 on success. The dest file is a
// copy of the source so the signature can be saved incrementally.
TempStr SignDocumentResultTemp(Str pdfPath, Str destPath, Str thumbprint, Str certPath, Str certPassword, Str imagePath,
                               int appearanceFlags, int certifyLevel, int lockFlags, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&out, exitCodeOut](Str msg) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    if (len(thumbprint) == 0 && len(certPath) == 0) {
        return fail(StrL("ERROR need thumbprint or certPath\n"));
    }
    if (!file::Exists(pdfPath)) {
        return fail(fmt("ERROR pdf-missing path=%s\n", pdfPath));
    }
    if (!file::Copy(destPath, pdfPath, false)) {
        return fail(fmt("ERROR copy-failed dest=%s\n", destPath));
    }

    EngineBase* engine = CreateEngineFromFile(destPath, nullptr, false);
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", destPath));
    }

    PdfSignArgs args;
    args.certThumbprint = thumbprint;
    args.certPath = certPath;
    args.certPassword = certPassword;
    args.imagePath = imagePath;
    args.appearanceFlags = appearanceFlags;
    args.certifyLevel = certifyLevel;
    args.lockFields = (lockFlags & 1) != 0;
    args.lockDocument = (lockFlags & 2) != 0;
    args.pageNo = 1;
    StrVec fieldNames;
    Vec<int> fieldPages;
    EngineMupdfGetUnsignedSignatureFields(engine, fieldNames, fieldPages);
    if (len(fieldNames) > 0) {
        args.fieldName = fieldNames[0];
        args.pageNo = fieldPages[0];
    }

    Str err;
    bool ok = EngineMupdfSignDocument(engine, args, &err);
    if (!ok) {
        TempStr msg = fmt("ERROR sign-failed %s\n", err ? err : StrL("(no message)"));
        str::Free(err);
        SafeEngineRelease(&engine);
        return fail(msg);
    }
    str::Free(err);

    if (!EngineMupdfSaveUpdated(engine, destPath, {})) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR save-failed\n"));
    }
    SafeEngineRelease(&engine);
    out.Append(StrL("ok=1\n"));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

static int JpegSofComponents(Str jpeg) {
    ByteReader r(jpeg);
    int n = len(jpeg);
    if (n < 4 || r.UInt8(0) != 0xFF || r.UInt8(1) != 0xD8) {
        return 0;
    }
    int i = 2;
    while (i + 9 < n) {
        if (r.UInt8(i) != 0xFF) {
            return 0;
        }
        u8 marker = r.UInt8(i + 1);
        if (marker == 0xDA || marker == 0xD9) {
            return 0;
        }
        if (marker >= 0xD0 && marker <= 0xD7) {
            i += 2;
            continue;
        }
        if (marker == 0x01) {
            i += 2;
            continue;
        }
        u16 seglen = r.UInt16BE(i + 2);
        if (seglen < 2) {
            return 0;
        }
        if (marker >= 0xC0 && marker <= 0xC3) {
            return r.UInt8(i + 9);
        }
        i += 2 + (int)seglen;
    }
    return 0;
}

static u16 TiffPhotometric(Str tiff) {
    ByteReader r(tiff);
    int n = len(tiff);
    if (n < 8 || r.UInt8(0) != 'I' || r.UInt8(1) != 'I') {
        return 0;
    }
    u32 ifd = r.UInt32LE(4);
    if (ifd + 2 > (u32)n) {
        return 0;
    }
    u16 count = r.UInt16LE((int)ifd);
    for (u16 i = 0; i < count; i++) {
        int e = (int)ifd + 2 + ((int)i * 12);
        if (e + 12 > n) {
            break;
        }
        if (r.UInt16LE(e) == 262) {
            return r.UInt16LE(e + 8);
        }
    }
    return 0;
}

// PDF with a DeviceCMYK JPEG (PDF polarity), then Save Image as JPEG/TIFF.
// JPEG must stay CMYK with Adobe invert so it is not a negative; TIFF must
// stay CMYK (not RGB).
TempStr CmykImageSaveResultTemp(Str jpegPath, Str tiffPath, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        if (!str::EndsWith(msg, StrL("\n"))) {
            out.AppendChar('\n');
        }
        return ToStrTemp(out);
    };
    if (len(jpegPath) == 0 || len(tiffPath) == 0) {
        return fail(StrL("ERROR bad-args"));
    }

    PdfCreator pdf;
    if (!pdf.ctx || !pdf.doc) {
        return fail(StrL("ERROR pdf-create"));
    }
    fz_context* ctx = pdf.ctx;
    fz_pixmap* pix = nullptr;
    fz_buffer* jpegBuf = nullptr;
    Str jpegSrc;
    bool built = false;
    fz_var(pix);
    fz_var(jpegBuf);

    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_cmyk(ctx), 32, 32, nullptr, 0);
        fz_clear_pixmap(ctx, pix);
        for (int y = 0; y < 32; y++) {
            u8* p = pix->samples + ((size_t)y * (size_t)pix->stride);
            for (int x = 0; x < 32; x++) {
                p[0] = 200;
                p[1] = 10;
                p[2] = 20;
                p[3] = 30;
                p += 4;
            }
        }
        // Adobe polarity so PdfCreator (standalone JPEG → Decode invert) embeds
        // a typical Photoshop-style DeviceCMYK JPEG.
        jpegBuf = fz_new_buffer_from_pixmap_as_jpeg(ctx, pix, fz_default_color_params, 95, 1);
        unsigned char* data = nullptr;
        size_t n = fz_buffer_storage(ctx, jpegBuf, &data);
        if (data && n > 0 && n <= (size_t)INT_MAX) {
            jpegSrc = Str((char*)data, (int)n);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        jpegSrc = {};
    }
    if (jpegSrc) {
        built = pdf.AddPageFromImageData(jpegSrc, 72.f);
    }
    fz_drop_buffer(ctx, jpegBuf);
    fz_drop_pixmap(ctx, pix);
    if (!built) {
        return fail(StrL("ERROR embed-cmyk-jpeg"));
    }

    TempStr pdfPath = GetTempFilePathTemp(StrL("cmyksave"));
    if (len(pdfPath) == 0 || !pdf.SaveToFile(pdfPath)) {
        return fail(StrL("ERROR save-pdf"));
    }

    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        file::Delete(pdfPath);
        return fail(StrL("ERROR engine-create-failed"));
    }
    if (!engine->BenchLoadPage(1)) {
        SafeEngineRelease(&engine);
        file::Delete(pdfPath);
        return fail(StrL("ERROR page-load-failed"));
    }
    Vec<IPageElement*> els = engine->GetElements(1);
    IPageElement* imgEl = nullptr;
    for (IPageElement* el : els) {
        if (el && el->Is(kindPageElementImage)) {
            imgEl = el;
            break;
        }
    }
    if (!imgEl) {
        SafeEngineRelease(&engine);
        file::Delete(pdfPath);
        return fail(StrL("ERROR no-image-element"));
    }
    Str jpeg = engine->GetImageDataForPageElement(imgEl);
    SafeEngineRelease(&engine);
    file::Delete(pdfPath);
    if (len(jpeg) == 0) {
        return fail(StrL("ERROR no-image-data"));
    }
    bool wroteJpeg = file::WriteFile(jpegPath, jpeg);
    bool wroteTiff = TrySaveOriginalAsCmykTiff(jpeg, tiffPath);
    int nComp = JpegSofComponents(jpeg);
    int cw = 0, ch = 0, cstride = 0;
    Vec<u8> cmyk;
    bool decoded = DecodeJpegToCmyk(jpeg, cw, ch, cstride, cmyk);
    int jc = 0, jm = 0, jy = 0, jk = 0;
    if (decoded && cstride >= 4 && len(cmyk) >= 4) {
        jc = cmyk[0];
        jm = cmyk[1];
        jy = cmyk[2];
        jk = cmyk[3];
    }
    Str tiff = file::ReadFile(tiffPath);
    u16 photo = TiffPhotometric(tiff);
    str::Free(tiff);
    str::Free(jpeg);

    out.Append(fmt("jpeg_ok=%d jpeg_n=%d jpeg_c=%d jpeg_m=%d jpeg_y=%d jpeg_k=%d tiff_ok=%d tiff_photo=%d\n",
                   (int)wroteJpeg, nComp, jc, jm, jy, jk, (int)wroteTiff, (int)photo));
    if (exitCodeOut) {
        *exitCodeOut = (wroteJpeg && wroteTiff && nComp == 4 && photo == 5) ? 0 : 1;
    }
    return ToStrTemp(out);
}

TempStr PixmapRgbHexTemp(Pixmap* px, int x, int y) {
    int bpp = PixmapBytesPerPixel(px->format);
    u8* p = px->data + ((size_t)y * (size_t)px->stride) + ((size_t)x * (size_t)bpp);
    // BGR order in memory
    return fmt("%02x%02x%02x", (int)p[2], (int)p[1], (int)p[0]);
}

// Toggle the idx-th (0-based) checkbox / radio widget on pageNo, as a click
// on it would. Reports the field value before and after.
TempStr ToggleFormButtonResultTemp(int pageNo, int idx, int* exitCodeOut) {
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
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return fail(StrL("NOTREADY no-doc"), 2);
    }
    if (!dm->ValidPageNo(pageNo)) {
        return fail(fmt("ERROR invalid-page pageNo=%d pageCount=%d", pageNo, dm->PageCount()));
    }

    Vec<Annotation*> widgets;
    EngineMupdfGetPageWidgets(dm->GetEngine(), pageNo, widgets);
    Annotation* button = nullptr;
    int nButtons = 0;
    for (Annotation* w : widgets) {
        int wt = GetWidgetType(w);
        if (wt != PDF_WIDGET_TYPE_CHECKBOX && wt != PDF_WIDGET_TYPE_RADIOBUTTON) {
            continue;
        }
        if (nButtons == idx) {
            button = w;
        }
        nButtons++;
    }
    if (!button) {
        return fail(fmt("ERROR no-button idx=%d buttons=%d", idx, nButtons));
    }

    TempStr before = str::DupTemp(GetWidgetValue(button));
    bool toggled = ToggleFormButton(button);
    TempStr after = str::DupTemp(GetWidgetValue(button));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    out.Append(fmt("OK toggled=%d before='%s' after='%s' buttons=%d\n", (int)toggled, before, after, nButtons));
    return ToStrTemp(out);
}

// Set the idx-th combo box / list box on a page to `value` as picking it does:
// "OK before='a' after='b'"
TempStr SetFormChoiceResultTemp(int pageNo, int idx, Str value, int* exitCodeOut) {
    if (exitCodeOut) {
        *exitCodeOut = 1;
    }
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        if (exitCodeOut) {
            *exitCodeOut = 2;
        }
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    if (!dm->ValidPageNo(pageNo)) {
        return fmt("ERROR invalid-page pageNo=%d\n", pageNo);
    }
    Vec<Annotation*> widgets;
    EngineMupdfGetPageWidgets(dm->GetEngine(), pageNo, widgets);
    Annotation* choice = nullptr;
    int n = 0;
    for (Annotation* w : widgets) {
        int wt = GetWidgetType(w);
        if (wt != PDF_WIDGET_TYPE_COMBOBOX && wt != PDF_WIDGET_TYPE_LISTBOX) {
            continue;
        }
        if (n == idx) {
            choice = w;
        }
        n++;
    }
    if (!choice) {
        return fmt("ERROR no-choice idx=%d choices=%d\n", idx, n);
    }
    TempStr before = str::DupTemp(GetWidgetValue(choice));
    bool ok = SetWidgetChoiceValue(choice, value);
    TempStr after = str::DupTemp(GetWidgetValue(choice));
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return fmt("OK before='%s' after='%s'\n", before, after);
}

// Render one page and count red / non-white pixels (issue #3415: WebP in EPUB paints).
TempStr PageRenderColorsResultTemp(Str path, int* exitCodeOut, int pageNo, int zoomPercent, RenderTarget target) {
    str::Builder out;
    auto fail = [&out, exitCodeOut](Str msg) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    EngineBase* engine = nullptr;
    bool ownEngine = true;
    if (len(gWindows) > 0 && gWindows[0]) {
        WindowTab* tab = gWindows[0]->CurrentTab();
        if (tab && tab->filePath && str::EqI(tab->filePath, path)) {
            DisplayModel* dm = tab->AsFixed();
            engine = dm ? dm->GetEngine() : nullptr;
            ownEngine = false;
        }
    }
    if (!engine) {
        engine = CreateEngineFromFile(path, nullptr, false);
        ownEngine = true;
    }
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", path));
    }
    if (pageNo < 1) {
        pageNo = 1;
    }
    auto release = [&]() {
        if (ownEngine) {
            SafeEngineRelease(&engine);
        }
    };
    if (pageNo > engine->PageCount()) {
        int nPages = engine->PageCount();
        release();
        return fail(fmt("ERROR bad-page page=%d pages=%d\n", pageNo, nPages));
    }
    if (!engine->BenchLoadPage(pageNo)) {
        release();
        return fail(StrL("ERROR page-load-failed\n"));
    }

    float zoom = zoomPercent > 0 ? (float)zoomPercent / 100.f : 1.f;
    RenderPageArgs rargs(pageNo, zoom, 0, nullptr, target);
    Pixmap* bmp = engine->RenderPage(rargs);
    if (!bmp || !bmp->data) {
        FreePixmap(bmp);
        int nPages = engine->PageCount();
        release();
        return fail(fmt("ERROR render-failed page=%d pages=%d\n", pageNo, nPages));
    }
    Pixmap* rgb = bmp;
    if (bmp->format != PixmapFormat::BGRA8 && bmp->format != PixmapFormat::BGR8 && bmp->format != PixmapFormat::RGBA8) {
        rgb = EnsureReadablePixmap(bmp);
    }
    if (!rgb || !rgb->data) {
        int srcFmt = (int)bmp->format;
        FreePixmap(bmp);
        release();
        return fail(fmt("ERROR pixmap-convert-failed fmt=%d\n", srcFmt));
    }
    int bpp = PixmapBytesPerPixel(rgb->format);
    int red = 0;
    int blue = 0;
    int nonWhite = 0;
    int gray = 0;
    // bounding box of the non-white pixels
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    int darkLeft = 0;
    int leftX = (rgb->width * 45) / 100;
    int rMin = 255, rMax = 0, gMin = 255, gMax = 0, bMin = 255, bMax = 0;
    if (bpp >= 3) {
        for (int y = 0; y < rgb->height; y++) {
            const u8* row = rgb->data + ((size_t)y * (size_t)rgb->stride);
            for (int x = 0; x < rgb->width; x++) {
                const u8* px = row + ((size_t)x * bpp);
                int r, g, b;
                if (rgb->format == PixmapFormat::RGBA8) {
                    r = px[0];
                    g = px[1];
                    b = px[2];
                } else {
                    b = px[0];
                    g = px[1];
                    r = px[2];
                }
                if (r < 250 || g < 250 || b < 250) {
                    if (nonWhite == 0) {
                        bx0 = x, by0 = y, bx1 = x + 1, by1 = y + 1;
                    }
                    bx0 = std::min(bx0, x);
                    by0 = std::min(by0, y);
                    bx1 = std::max(bx1, x + 1);
                    by1 = std::max(by1, y + 1);
                    nonWhite++;
                }
                // mid-tones: what a blurred black-and-white image is made of
                if (r >= 64 && r <= 192 && g >= 64 && g <= 192 && b >= 64 && b <= 192) {
                    gray++;
                }
                if (r > 180 && g < 80 && b < 80) {
                    red++;
                }
                if (b > 180 && r < 80 && g < 80) {
                    blue++;
                }
                if (x < leftX && r < 80 && g < 80 && b < 80) {
                    darkLeft++;
                }
                if (r < rMin) {
                    rMin = r;
                }
                if (r > rMax) {
                    rMax = r;
                }
                if (g < gMin) {
                    gMin = g;
                }
                if (g > gMax) {
                    gMax = g;
                }
                if (b < bMin) {
                    bMin = b;
                }
                if (b > bMax) {
                    bMax = b;
                }
            }
        }
    }
    int spread = (rMax - rMin) + (gMax - gMin) + (bMax - bMin);
    out.Append(
        fmt("red=%d nonwhite=%d size=%dx%d pages=%d page=%d blue=%d spread=%d darkLeft=%d gray=%d box=%d,%d,%d,%d\n",
            red, nonWhite, rgb->width, rgb->height, engine->PageCount(), pageNo, blue, spread, darkLeft, gray, bx0, by0,
            bx1, by1));
    if (rgb != bmp) {
        FreePixmap(rgb);
    }
    FreePixmap(bmp);
    if (ownEngine) {
        SafeEngineRelease(&engine);
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// A BGRA8 heap pixmap is readable. A GDI DIB is readable only after a copy.
Pixmap* EnsureReadablePixmap(Pixmap* p) {
    if (!p) {
        return nullptr;
    }
    if (p->data && p->format == PixmapFormat::BGRA8) {
        return p;
    }
#if OS_WIN
    return PixmapCopyAs32bppDIB(p);
#else
    return nullptr;
#endif
}

// a spot on pageNo with no text under it, in canvas pixels
// tests/touch-long-press-select.ts: where to touch, in screen pixels.
// "word <w>": the center of word w on page 1. "state": the touch selection
// handles, their centers when shown.
TempStr TouchSelResultTemp(Str action, Str word, int* exitCodeOut) {
    auto finish = [&](TempStr msg, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return msg;
    };
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return finish(str::DupTemp(StrL("NOTREADY no-doc")), 2);
    }
    if (str::Eq(action, StrL("word"))) {
        double wx = 0, wy = 0;
        if (!FindWordCenter(dm->GetEngine(), 1, word, &wx, &wy)) {
            return finish(str::DupTemp(StrL("ERROR word-not-found")), 1);
        }
        Point pt = CanvasToScreenPt(win, dm->CvtToScreen(1, PointF((float)wx, (float)wy)));
        return finish(fmt("OK %d %d", pt.x, pt.y), 0);
    }
    if (!str::Eq(action, StrL("state"))) {
        return finish(str::DupTemp(StrL("ERROR unknown action")), 1);
    }
    Rect start, end;
    if (!win->touchSelHandles || !GetTouchSelHandleRects(win, start, end)) {
        return finish(str::DupTemp(StrL("OK handles=0")), 0);
    }
    Point s = CanvasToScreenPt(win, Point(start.x + start.dx / 2, start.y + start.dy / 2));
    Point e = CanvasToScreenPt(win, Point(end.x + end.dx / 2, end.y + end.dy / 2));
    return finish(fmt("OK handles=1 dragging=%d start=%d,%d end=%d,%d", (int)win->touchSelDragging, s.x, s.y, e.x, e.y),
                  0);
}

Point FindEmptySpotOnPage(MainWindow* win, DisplayModel* dm, int pageNo) {
    Rect client = Rect(0, 0, win->canvasRc.dx, win->canvasRc.dy);
    constexpr int kStep = 8;
    for (int y = client.y + kStep; y < client.y + client.dy; y += kStep) {
        for (int x = client.x + kStep; x < client.x + client.dx; x += kStep) {
            Point pt{x, y};
            if (dm->GetPageNoByPoint(pt) != pageNo) {
                continue;
            }
            if (dm->IsOverText(pt)) {
                continue;
            }
            if (dm->GetElementAtPos(pt, nullptr)) {
                continue;
            }
            return pt;
        }
    }
    return Point{};
}

// Color histogram of a page rendered with the CAD enhancement forced on.
// tests/issue-5937.ts.
TempStr CadEnhanceColorsResultTemp(Str path, int pageNo, int zoomPercent, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&out, exitCodeOut](Str msg) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    SetEngineeringDrawingEnhanceMode(StrL("on"));
    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", path));
    }
    if (pageNo < 1 || pageNo > engine->PageCount()) {
        SafeEngineRelease(&engine);
        return fail(fmt("ERROR bad-page page=%d\n", pageNo));
    }
    if (!EngineMupdfCadEnhanceActive(engine)) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR cad-enhance-not-active\n"));
    }

    float zoom = (float)zoomPercent / 100.f;
    RenderPageArgs args(pageNo, zoom, 0);
    Pixmap* bmp = engine->RenderPage(args);
    if (!bmp) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR render-failed\n"));
    }
    Pixmap* rgb = EnsureReadablePixmap(bmp);
    if (!rgb) {
        FreePixmap(bmp);
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR pixmap-convert-failed\n"));
    }

    int counts[256] = {};
    for (int y = 0; y < rgb->height; y++) {
        const u8* row = rgb->data + ((size_t)y * (size_t)rgb->stride);
        for (int x = 0; x < rgb->width; x++) {
            const u8* px = row + ((size_t)x * 4);
            if (px[0] == px[1] && px[1] == px[2]) {
                counts[px[0]]++;
            }
        }
    }
    out.Append(fmt("size=%dx%d\n", rgb->width, rgb->height));
    if (engine->HasErrors()) {
        out.Append(fmt("errors=%s\n", engine->GetErrorsTextTemp()));
    }
    for (int i = 0; i < 256; i++) {
        if (counts[i] >= 64) {
            out.Append(fmt("gray=%d count=%d\n", i, counts[i]));
        }
    }
    if (rgb != bmp) {
        FreePixmap(rgb);
    }
    FreePixmap(bmp);
    SafeEngineRelease(&engine);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Render an image page and report dest size plus the RGB of the left and right
// edge pixels. clipKind=1 uses the slightly-off page rect that Copy Selection
// produces after CvtFromScreen (issue #3434).
// clipKind values of ImageRenderEdgesResultTemp
constexpr int kClipSelection = 1;

constexpr int kClipRightHalfTile = 2;

constexpr int kClipFullPageTile = 3;

// Render an image page and report dest size plus the RGB of the left and right
// edge pixels. clipKind 1 is the copy-selection rect, 2 a right-half tile
// after a full-page render, 3 the page/pixel round trip.
TempStr ImageRenderEdgesResultTemp(Str path, int zoomPercent, int clipKind, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", path));
    }
    RectF box = engine->PageMediabox(1);
    float zoom = (float)zoomPercent / 100.f;
    RectF clip;
    RectF* pageRect = nullptr;
    if (clipKind == kClipSelection) {
        // same half-pixel pull-back CvtFromScreen applies to a pixel-aligned
        // selection of the whole image
        clip = RectF(-0.499f, -0.499f, box.dx, box.dy);
        pageRect = &clip;
    }
    if (clipKind == kClipRightHalfTile) {
        // full render first so mupdf caches the whole decoded image, then a
        // tile of the right half
        RenderPageArgs full(1, zoom, 0, nullptr, RenderTarget::Export);
        FreePixmap(engine->RenderPage(full));
        clip = RectF(box.dx / 2, 0, box.dx / 2, box.dy);
        pageRect = &clip;
    }
    Rect tile;
    if (clipKind == kClipFullPageTile) {
        tile = engine->Transform(box, 1, zoom, 0).Round();
        clip = engine->Transform(ToRectF(tile), 1, zoom, 0, true);
        pageRect = &clip;
    }
    RenderPageArgs args(1, zoom, 0, pageRect, RenderTarget::Export);
    Pixmap* bmp = engine->RenderPage(args);
    if (!bmp) {
        SafeEngineRelease(&engine);
        return fail(fmt("ERROR render-failed box=%gx%g zoom=%g\n", box.dx, box.dy, zoom));
    }
    if (bmp->width < 2 || bmp->height < 1 || !bmp->data) {
        TempStr msg = fmt("ERROR pixmap-too-small bmp=%dx%d fmt=%d box=%gx%g\n", bmp->width, bmp->height,
                          (int)bmp->format, box.dx, box.dy);
        FreePixmap(bmp);
        SafeEngineRelease(&engine);
        return fail(msg);
    }
    int bpp = PixmapBytesPerPixel(bmp->format);
    if (bpp < 3) {
        int srcFmt = (int)bmp->format;
        FreePixmap(bmp);
        SafeEngineRelease(&engine);
        return fail(fmt("ERROR pixmap-fmt=%d\n", srcFmt));
    }

    auto pixel = [&](int x, int y, int* r, int* g, int* b) {
        const u8* px = bmp->data + ((size_t)y * (size_t)bmp->stride) + ((size_t)x * bpp);
        if (bmp->format == PixmapFormat::RGBA8) {
            *r = px[0];
            *g = px[1];
            *b = px[2];
        } else {
            *b = px[0];
            *g = px[1];
            *r = px[2];
        }
    };
    int lr, lg, lb, rr, rg, rb;
    pixel(0, bmp->height / 2, &lr, &lg, &lb);
    pixel(bmp->width - 1, bmp->height / 2, &rr, &rg, &rb);
    out.Append(fmt("size=%dx%d left=%d,%d,%d right=%d,%d,%d", bmp->width, bmp->height, lr, lg, lb, rr, rg, rb));
    if (clipKind == kClipFullPageTile) {
        out.Append(fmt(" tile=%dx%d", tile.dx, tile.dy));
    }
    out.Append(StrL("\n"));

    FreePixmap(bmp);
    SafeEngineRelease(&engine);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// stamp an image onto page 1 and count red pixels. tests/issue-1744.ts.
TempStr ImageInsertResultTemp(Str pdfPath, Str imagePath, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&out, exitCodeOut](Str msg) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    EngineBase* engine = CreateEngineFromFile(pdfPath, nullptr, false);
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", pdfPath));
    }
    if (!EngineSupportsAnnotations(engine)) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR annots-not-supported\n"));
    }
    Str data = file::ReadFile(imagePath);
    Pixmap* image = PixmapFromData(data);
    str::Free(data);
    if (!image) {
        SafeEngineRelease(&engine);
        return fail(fmt("ERROR image-load-failed path=%s\n", imagePath));
    }
    if (!engine->BenchLoadPage(1)) {
        FreePixmap(image);
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR page-load-failed\n"));
    }

    AnnotCreateArgs args{AnnotationType::Stamp};
    args.stampImage = image;
    Annotation* annot = EngineMupdfCreateAnnotation(engine, 1, PointF{72.f, 100.f}, &args);
    if (!annot) {
        TempStr msg = fmt("ERROR stamp-create-failed fmt=%d %dx%d\n", (int)image->format, image->width, image->height);
        FreePixmap(image);
        SafeEngineRelease(&engine);
        return fail(msg);
    }
    FreePixmap(image);

    Vec<Annotation*> annots;
    EngineGetAnnotations(engine, annots);
    int nAnnots = len(annots);
    RectF ar = GetRect(annot);
    out.Append(fmt("annot=%s rect=%g,%g,%g,%g\n", AnnotationReadableNameTemp(Type(annot)), ar.x, ar.y, ar.dx, ar.dy));

    RenderPageArgs rargs(1, 1.f, 0, nullptr, RenderTarget::Export);
    Pixmap* bmp = engine->RenderPage(rargs);
    if (!bmp || !bmp->data) {
        FreePixmap(bmp);
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR render-failed\n"));
    }
    Pixmap* rgb = EnsureReadablePixmap(bmp);
    if (!rgb || !rgb->data) {
        int srcFmt = (int)bmp->format;
        FreePixmap(bmp);
        SafeEngineRelease(&engine);
        return fail(fmt("ERROR pixmap-convert-failed fmt=%d\n", srcFmt));
    }
    int bpp = PixmapBytesPerPixel(rgb->format);
    int red = 0;
    int nonWhite = 0;
    if (bpp >= 3) {
        for (int y = 0; y < rgb->height; y++) {
            const u8* row = rgb->data + ((size_t)y * (size_t)rgb->stride);
            for (int x = 0; x < rgb->width; x++) {
                const u8* px = row + ((size_t)x * bpp);
                int r, g, b;
                if (rgb->format == PixmapFormat::RGBA8) {
                    r = px[0];
                    g = px[1];
                    b = px[2];
                } else {
                    b = px[0];
                    g = px[1];
                    r = px[2];
                }
                if (r < 250 || g < 250 || b < 250) {
                    nonWhite++;
                }
                if (r > 180 && g < 80 && b < 80) {
                    red++;
                }
            }
        }
    }
    out.Append(fmt("annots=%d red=%d nonwhite=%d size=%dx%d\n", nAnnots, red, nonWhite, rgb->width, rgb->height));
    if (rgb != bmp) {
        FreePixmap(rgb);
    }
    FreePixmap(bmp);
    SafeEngineRelease(&engine);
    if (exitCodeOut) {
        *exitCodeOut = (nAnnots >= 1 && red > 50) ? 0 : 1;
    }
    if (nAnnots < 1 || red <= 50) {
        out.Append(StrL("ERROR stamp-not-visible\n"));
    }
    return ToStrTemp(out);
}

// View vs print ink. A print-only OCG must still paint for print (issue #6101).
TempStr PageRenderViewPrintResultTemp(Str path, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&out, exitCodeOut](Str msg) {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        out.Append(msg);
        return ToStrTemp(out);
    };

    EngineBase* engine = CreateEngineFromFile(path, nullptr, false);
    if (!engine) {
        return fail(fmt("ERROR engine-create-failed path=%s\n", path));
    }
    if (!engine->BenchLoadPage(1)) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR page-load-failed\n"));
    }

    // print renders without AA; match it so only the OCGs differ
    engine->disableAntiAlias = true;
    RenderPageArgs viewArgs(1, 1.f, 0, nullptr, RenderTarget::View);
    RenderPageArgs printArgs(1, 1.f, 0, nullptr, RenderTarget::Print);
    Pixmap* viewRaw = engine->RenderPage(viewArgs);
    Pixmap* printRaw = engine->RenderPage(printArgs);
    if (!viewRaw || !viewRaw->data || !printRaw || !printRaw->data) {
        FreePixmap(viewRaw);
        FreePixmap(printRaw);
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR render-failed\n"));
    }
    Pixmap* view = EnsureReadablePixmap(viewRaw);
    Pixmap* print = EnsureReadablePixmap(printRaw);
    if (!view || !view->data || !print || !print->data) {
        if (view != viewRaw) {
            FreePixmap(view);
        }
        if (print != printRaw) {
            FreePixmap(print);
        }
        FreePixmap(viewRaw);
        FreePixmap(printRaw);
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR pixmap-convert-failed\n"));
    }

    int viewN = CountNonWhitePixels(view);
    int printN = CountNonWhitePixels(print);
    out.Append(fmt("viewNonwhite=%d printNonwhite=%d viewSize=%dx%d printSize=%dx%d\n", viewN, printN, view->width,
                   view->height, print->width, print->height));
    if (view != viewRaw) {
        FreePixmap(view);
    }
    if (print != printRaw) {
        FreePixmap(print);
    }
    FreePixmap(viewRaw);
    FreePixmap(printRaw);
    SafeEngineRelease(&engine);
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Navigate to {chapter, page} (clamped) and report where it landed.
TempStr GoToLocationResultTemp(int chapter, int page, int* exitCodeOut) {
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
    Location want = ctrl->ClampLocation({chapter, page});
    ctrl->GoToLocation(want, true);
    Location got = ctrl->CurrentLocation();
    out.Append(fmt("OK chapter=%d page=%d\n", got.chapter, got.page));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// GoToPage on a background tab so UpdateScrollbars sees a non-current dm.
TempStr HiddenTabGoToPageResultTemp(int* exitCodeOut) {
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
    if (!win) {
        return fail(StrL("NOTREADY no-window"), 2);
    }

    DisplayModel* dm = nullptr;
    for (WindowTab* tab : win->Tabs()) {
        if (tab && !IsCurrentTab(win, tab) && tab->AsFixed()) {
            dm = tab->AsFixed();
            break;
        }
    }
    if (!dm) {
        return fail(StrL("NOTREADY no-hidden-doc"), 2);
    }

    dm->GoToPage(dm->CurrentPageNo(), false);
    out.Append(StrL("OK\n"));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

bool WordCenterOnScreen(DisplayModel* dm, Str word, Point* ptOut) {
    Rect box = FirstPageWordBounds(dm, word);
    if (box.IsEmpty()) {
        return false;
    }
    PointF center{(float)box.x + ((float)box.dx / 2.f), (float)box.y + ((float)box.dy / 2.f)};
    *ptOut = dm->CvtToScreen(1, center);
    return true;
}

TempStr CtrlDoubleClickWordsResultTemp(Str word1, Str word2, int* exitCodeOut) {
    auto finish = [&](Str msg, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return str::DupTemp(msg);
    };
    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!dm || !tab || !dm->GetEngine()->TryGetTextForPage(1)) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }
    Point p1, p2;
    if (!WordCenterOnScreen(dm, word1, &p1) || !WordCenterOnScreen(dm, word2, &p2)) {
        return finish(StrL("ERROR word-not-found"), 1);
    }
    TestDoubleClickAt(win, p1, false);
    TestDoubleClickAt(win, p2, true);
    bool isTextOnly = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("|"), isTextOnly);
    int ranges = len(dm->textSelection->Ranges());
    return finish(fmt("ranges=%d text=%s", ranges, text), 0);
}

#endif // !OS_WASM

// "state": tip=<0|1> dialog=<0|1> text=<what the tip shows>
// "accel": the command that Alt+T runs
TempStr TranslateTipTestResultTemp(Str action, int* exitCodeOut) {
    *exitCodeOut = 0;
    if (str::Eq(action, StrL("accel"))) {
        int cmd = AcceleratorCmd('T', false, false, true, false);
        return fmt("cmd=%d", cmd);
    }
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!str::Eq(action, StrL("state")) || !win) {
        *exitCodeOut = 1;
        return str::DupTemp(StrL("expected action state or accel, and a window"));
    }
    TempStr text = TranslateTipUITextTemp(win);
    bool dialog = IsSelectionTranslateDialogOpen();
    return fmt("tip=%d dialog=%d text=%s", len(text) > 0 ? 1 : 0, dialog ? 1 : 0, text);
}

static IPageDestination* FirstLinkDestOnPage(EngineBase* engine, int pageNo) {
    if (!engine) {
        return nullptr;
    }
    Vec<IPageElement*> els = engine->GetElements(pageNo);
    for (IPageElement* el : els) {
        if (!el || !el->Is(kindPageElementDest)) {
            continue;
        }
        IPageDestination* dest = el->AsLink();
        if (dest) {
            return dest;
        }
    }
    return nullptr;
}

// Follow the first internal link on page 1 after pinning the viewport to the
// left; used by tests/issue-5064.ts (issue #5064).
TempStr ScrollToLinkResultTemp(int minViewportDelta, int* exitCodeOut, float zoom) {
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
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return fail(StrL("NOTREADY no-doc"));
    }

    dm->SetZoomVirtual(zoom, nullptr);
    dm->Relayout(zoom, dm->rotation);
    dm->viewPort.x = 0;
    dm->RecalcVisibleParts();
    dm->RenderVisibleParts();

    int before = dm->viewPort.x;
    IPageDestination* dest = FirstLinkDestOnPage(dm->GetEngine(), 1);
    if (!dest) {
        return fail(StrL("ERROR no-link"));
    }

    win->ctrl->HandleLink(dest, win->linkHandler);

    int after = dm->viewPort.x;
    int delta = after - before;
    bool ok = delta >= minViewportDelta;
    // where the destination's top-left ended up in the canvas, for vertical checks
    TempStr where = TempStr{};
    RectF destRc = dest->GetRect();
    int destPage = dest->pageNo;
    if (destPage > 0 && destRc.x != kDestUseDefault && destRc.y != kDestUseDefault) {
        Point pt = dm->CvtToScreen(destPage, destRc.TL());
        where = fmt(" dest_rect=%g,%g,%g,%g dest_screen=%d,%d viewport=%d,%d,%d,%d", destRc.x, destRc.y, destRc.dx,
                    destRc.dy, pt.x, pt.y, dm->viewPort.x, dm->viewPort.y, dm->viewPort.dx, dm->viewPort.dy);
    }
    if (ok) {
        out.Append(fmt("OK viewport_before=%d viewport_after=%d delta=%d%s\n", before, after, delta, where));
    } else {
        out.Append(fmt("FAIL viewport_before=%d viewport_after=%d delta=%d min=%d%s\n", before, after, delta,
                       minViewportDelta, where));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}
