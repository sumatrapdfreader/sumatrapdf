/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#if defined(SUMATRA_NG)
#include "gui/GpuiBridge.h"
#else
#include "base/Base.h"
#endif
#include "gui/Dpi.h"
#if !defined(SUMATRA_NG)
#include "base/AutoWin.h"
#include "base/Win.h"
#endif

#include "gui/UIModels.h"
#if !defined(SUMATRA_NG)
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/Gfx.h"
#endif

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#if !defined(SUMATRA_NG)
#include "Canvas.h"
#endif
#include "Commands.h"
#include "Accelerators.h"
#include "Selection.h"
#include "AnnotPlacement.h"
#if !defined(SUMATRA_NG)
#include "Toolbar.h"
#endif
#include "Notifications.h"
#include "Translations.h"
#if defined(SUMATRA_NG)
#include "VirtKeys.h"
#include "gui/DocCanvas.h"
#endif
#include "SelectTextKeyboard.h"

Kind kNotifTextSelectMode = "notifTextSelectMode";

#if defined(SUMATRA_NG)
constexpr int kCaretBlinkDefaultMs = 530;

static int CaretBlinkMs() {
#if OS_WIN
    uint ms = GetCaretBlinkTime();
    if (ms == 0 || ms == INFINITE) {
        return 0;
    }
    return (int)ms;
#else
    return kCaretBlinkDefaultMs;
#endif
}

// leaves the caret solid when blinking is turned off system-wide
static void ArmCaretBlink(MainWindow* win) {
    win->textSelectBlink.Cancel();
    int ms = CaretBlinkMs();
    if (ms > 0) {
        win->textSelectBlink.Arm(ms);
    }
}
#endif

static void RepaintTextSelect(MainWindow* win) {
    win->RedrawCanvas();
}

// Keyboard text selection, a.k.a. caret browsing: F7 puts a text caret in the
// page which the arrow keys move, so text can be selected and copied without
// the mouse (issues #4684, #4116). Shift + movement extends the selection, and
// `v` turns on visual mode, where plain movement extends it - the same two
// modes Vimium's caret / visual mode gives a web page.
//
// The caret is a position in the page's text stream: (page, glyph index), the
// same coordinates TextSelection works in, so extending the selection is just
// TextSelection::StartAt(anchor) + SelectUpTo(caret).

// text selection needs a fixed-page engine with extractable text. Image
// collections have no text and the browser-backed controllers (CHM, markdown)
// have no DisplayModel and do their own selection.
bool CanSelectTextWithKeyboard(MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSelection) {
        return false;
    }
    EngineBase* engine = dm->GetEngine();
    return engine && engine->CanSelectPageText();
}

bool SelectTextWithKeyboardActive(MainWindow* win) {
    return win && win->textSelectModeActive;
}

static int PageTextLen(EngineBase* engine, int pageNo) {
    int textLen = 0;
    engine->GetTextForPage(pageNo, &textLen);
    return textLen;
}

// Not every glyph has a box to work from: line breaks are zero-width and spaces
// can come back with no height. Find the nearest one that does, preferring the
// glyph before the caret so the caret lands at the end of the text to its left.
static bool GlyphHasBox(Rect* coords, int i) {
    return coords[i].dy > 0 && (coords[i].x || coords[i].dx);
}

static int NearestGlyphWithBox(Rect* coords, int textLen, int ix, bool* isBeforeOut) {
    ix = limitValue(ix, 0, textLen - 1);
    for (int i = ix; i >= 0; i--) {
        if (GlyphHasBox(coords, i)) {
            *isBeforeOut = i < ix;
            return i;
        }
    }
    for (int i = ix + 1; i < textLen; i++) {
        if (GlyphHasBox(coords, i)) {
            *isBeforeOut = false;
            return i;
        }
    }
    return -1;
}

// The annotation on the glyph the keyboard caret is on: in keyboard selection
// mode the annotation commands act on it instead of the mouse's (#6579).
Annotation* AnnotationAtCaret(MainWindow* win) {
    if (!SelectTextWithKeyboardActive(win) || AnnotationsAreDisabled()) {
        return nullptr;
    }
    DisplayModel* dm = win->AsFixed();
    int pageNo = win->textSelectPage;
    if (!dm || !dm->ValidPageNo(pageNo)) {
        return nullptr;
    }
    EngineBase* engine = dm->GetEngine();
    Rect* coords = nullptr;
    int textLen = 0;
    engine->GetTextForPage(pageNo, &textLen, &coords);
    if (textLen <= 0 || !coords) {
        return nullptr;
    }
    bool trailing = false;
    int ix = NearestGlyphWithBox(coords, textLen, win->textSelectGlyph, &trailing);
    if (ix < 0) {
        return nullptr;
    }
    RectF r = ToRectF(coords[ix]);
    PointF center{r.x + (r.dx / 2), r.y + (r.dy / 2)};
    return EngineGetAnnotationAtPos(engine, pageNo, center, 0, nullptr);
}

// Screen rects for the caret: the bar itself - on the leading edge of the glyph
// the caret sits before, or on the trailing edge of the glyph to its left when
// that glyph is the last one with a box (end of line, end of text) - and the
// glyph it is on, which is highlighted so the eye finds the caret in a page
// full of text. The bar sticks out above and below the line for the same reason.
static bool CaretScreenRects(MainWindow* win, Rect& barOut, Rect& glyphOut) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->ValidPageNo(win->textSelectPage)) {
        return false;
    }
    PageInfo* pi = dm->GetPageInfo(win->textSelectPage);
    if (!pi || !pi->isShown) {
        return false;
    }
    Rect* coords = nullptr;
    int textLen = 0;
    dm->GetEngine()->GetTextForPage(win->textSelectPage, &textLen, &coords);
    if (textLen <= 0 || !coords) {
        return false;
    }
    bool trailing = false;
    int ix = NearestGlyphWithBox(coords, textLen, win->textSelectGlyph, &trailing);
    if (ix < 0) {
        return false;
    }
    // past the last glyph the caret belongs after it, not before it
    trailing = trailing || win->textSelectGlyph >= textLen;
    Rect r = dm->CvtToScreen(win->textSelectPage, ToRectF(coords[ix]));
    glyphOut = r;
    // blue cursor: a thin bar centered on the glyph's leading edge (its trailing
    // edge at the end of a line), twice the glyph's height so it overhangs 50%
    // above and below - loud enough to find on a page of text
    int caretDx = std::max(DpiScale(5), 5);
    int edgeX = trailing ? r.x + r.dx : r.x;
    barOut = Rect{edgeX - (caretDx / 2), r.y - (r.dy / 2), caretDx, r.dy * 2};
    return true;
}

static bool CaretScreenRect(MainWindow* win, Rect& out) {
    Rect glyph;
    return CaretScreenRects(win, out, glyph);
}

// Scroll just enough to show the caret, like a text editor: one line down past
// the bottom scrolls one line (#6542). In single page mode go to its page first.
static void ScrollCaretIntoView(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm->PageShown(win->textSelectPage)) {
        // stepping across a page isn't a history entry
        bool suppress = dm->stableNavPoint.suppress;
        dm->stableNavPoint.suppress = true;
        win->ctrl->GoToPage(win->textSelectPage, false);
        dm->stableNavPoint.suppress = suppress;
    }

    Rect r;
    if (!CaretScreenRect(win, r)) {
        return;
    }
    // keep a line of context instead of parking the caret on the very edge
    int pad = r.dy / 2;
    r.y -= pad;
    r.dy += 2 * pad;
    Size view = dm->viewPort.Size();

    int dy = 0;
    if (r.y < 0) {
        dy = r.y;
    } else if (r.y + r.dy > view.dy) {
        dy = std::min(r.y + r.dy - view.dy, r.y);
    }
    int dx = 0;
    if (r.x < 0) {
        dx = r.x;
    } else if (r.x + r.dx > view.dx) {
        dx = r.x + r.dx - view.dx;
    }
    if (dx != 0) {
        dm->ScrollXBy(dx);
    }
    if (dy != 0) {
        dm->ScrollYBy(dy, false);
    }
}

// Push anchor..caret into the document's text selection (or clear it when the
// caret is just being moved around).
static void ApplySelection(MainWindow* win, bool selecting) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSelection) {
        return;
    }
#if !defined(SUMATRA_NG)
    bool hadTextSelection = len(dm->textSelection->result) > 0;
#endif
    if (!selecting) {
        dm->textSelection->Reset();
        dm->textSelection->startPage = dm->textSelection->endPage = -1;
        dm->textSelection->startGlyph = dm->textSelection->endGlyph = -1;
        DeleteOldSelectionInfo(win, false);
#if !defined(SUMATRA_NG)
        if (hadTextSelection) {
            ToolbarUpdateStateForWindow(win, false);
        }
#endif
        return;
    }
    dm->textSelection->StartAt(win->textSelectAnchorPage, win->textSelectAnchorGlyph);
    dm->textSelection->SelectUpTo(win->textSelectPage, win->textSelectGlyph);
    UpdateTextSelection(win, false);
#if !defined(SUMATRA_NG)
    bool hasTextSelection = len(dm->textSelection->result) > 0;
    if (hadTextSelection != hasTextSelection) {
        ToolbarUpdateStateForWindow(win, false);
    }
#endif
}

static void RestartCaretBlink(MainWindow* win) {
    win->textSelectCaretVisible = true;
#if defined(SUMATRA_NG)
    ArmCaretBlink(win);
#else
    if (!win->hwndCanvas) {
        return;
    }
    uint blinkMs = GetCaretBlinkTime();
    if (blinkMs == 0 || blinkMs == INFINITE) {
        // blinking turned off system-wide: leave the caret solid
        KillTimer(win->hwndCanvas, kTextSelectCaretTimerID);
        return;
    }
    SetTimer(win->hwndCanvas, kTextSelectCaretTimerID, blinkMs, nullptr);
#endif
}

#if defined(SUMATRA_NG)
void SelectTextWithKeyboardBlinkTick(MainWindow* win, int elapsedMs) {
    if (!SelectTextWithKeyboardActive(win) || !win->textSelectBlink.Tick(elapsedMs)) {
        return;
    }
    ArmCaretBlink(win);
    win->textSelectCaretVisible = !win->textSelectCaretVisible;
    RepaintTextSelect(win);
}
#else
void SelectTextWithKeyboardBlinkCaret(MainWindow* win) {
    if (!SelectTextWithKeyboardActive(win)) {
        return;
    }
    win->textSelectCaretVisible = !win->textSelectCaretVisible;
    RepaintTextSelect(win);
}
#endif

// Where the caret goes when the mode is turned on: the glyph nearest the
// top-left of the currently visible page area (so F7 starts where you are
// looking, not at document glyph 0 on CurrentPageNo). Any existing selection
// (e.g. one made with the mouse) is cleared - F7 starts fresh.
static void PlaceInitialCaret(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    TextSelection* ts = dm->textSelection;
    if (len(ts->result) > 0) {
        ApplySelection(win, false); // clear the existing selection
    }

    int pageNo = dm->FirstVisiblePageNo();
    if (!dm->ValidPageNo(pageNo)) {
        pageNo = win->ctrl->CurrentPageNo();
    }
    if (!dm->ValidPageNo(pageNo)) {
        pageNo = 1;
    }

    int glyph = 0;
    PageInfo* pi = dm->GetPageInfo(pageNo);
    if (pi && pi->isShown && PageTextLen(dm->GetEngine(), pageNo) > 0) {
        // top-left of the page's visible rectangle (viewport client coords)
        Rect viewRect(Point(), dm->GetViewPort().Size());
        Rect vis = pi->pageOnScreen.Intersect(viewRect);
        Point pt = vis.IsEmpty() ? Point(0, 0) : vis.TL();
        PointF pagePt = dm->CvtFromScreen(pt, pageNo);
        glyph = ts->FindClosestGlyphAt(pageNo, pagePt.x, pagePt.y);
        if (glyph < 0) {
            glyph = 0;
        }
    }

    win->textSelectPage = pageNo;
    win->textSelectGlyph = glyph;
    win->textSelectAnchorPage = pageNo;
    win->textSelectAnchorGlyph = glyph;
}

bool StopSelectTextWithKeyboard(MainWindow* win) {
    if (!win || !win->textSelectModeActive) {
        return false;
    }
    win->textSelectModeActive = false;
    win->textSelectModeVisual = false;
#if defined(SUMATRA_NG)
    win->textSelectBlink.Cancel();
    RemoveNotificationsForGroup(win, kNotifTextSelectMode);
    RepaintTextSelect(win);
#else
    if (win->hwndCanvas) {
        KillTimer(win->hwndCanvas, kTextSelectCaretTimerID);
        RemoveNotificationsForGroup(win->hwndCanvas, kNotifTextSelectMode);
    }
    RepaintTextSelect(win);
#endif
    return true;
}

static void ShowModeNotification(MainWindow* win) {
    NotificationCreateArgs args;
    SetNotifWindow(args, win);
    args.msg = win->textSelectModeVisual
                   ? Tr("**Arrows**: extend selection * **V**: cursor mode * "
                        "**Esc**: exit keyboard selection")
                   : Tr("**Arrows**: move the caret * **Shift+Arrows**: select * **V**: selection mode * "
                        "**Esc**: exit keyboard selection");
    // no timeout: the keys are the whole interface of this mode, so the hint
    // stays up for as long as the mode does (removed by StopSelectTextWithKeyboard).
    // The close button is still there for anyone who has learned them.
    args.timeoutMs = kNotifNoTimeout;
    args.groupId = kNotifTextSelectMode;
    // a full-width bar attached to the bottom, out of the way of the text being
    // selected at the top of the page. warning-colored so the mode is obvious
    args.corner = NotifCorner::BottomBar;
    args.warning = true;
    ShowNotification(args);
}

static bool HasTextSelection(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    return dm && dm->textSelection && len(dm->textSelection->result) > 0;
}

// Mouse-up of a highlighter selection. A keyboard selection finishes when Shift
// is released, or when visual mode is turned off.
static void CommitHighlighterSelection(MainWindow* win) {
    if (!SelectTextWithKeyboardActive(win) || !IsPlacingHighlighterAnnotation(win) || !HasTextSelection(win)) {
        return;
    }
    AnnotationPlacementOnSelectionStop(win);
}

// The selection was turned into markup. Leave the caret at its free end so the
// next selection continues from there.
bool KeepCaretAfterMarkup(MainWindow* win) {
    if (!SelectTextWithKeyboardActive(win)) {
        return false;
    }
    win->textSelectAnchorPage = win->textSelectPage;
    win->textSelectAnchorGlyph = win->textSelectGlyph;
    bool wasVisual = win->textSelectModeVisual;
    win->textSelectModeVisual = false;
    ApplySelection(win, false);
    if (wasVisual) {
        ShowModeNotification(win);
    }
    RestartCaretBlink(win);
    RepaintTextSelect(win);
    return true;
}

void SelectTextWithKeyboardOnKeyUp(MainWindow* win, int key) {
    if (!win || (key != VK_SHIFT && key != VK_LSHIFT && key != VK_RSHIFT)) {
        return;
    }
    CommitHighlighterSelection(win);
}

void ToggleSelectTextWithKeyboard(MainWindow* win) {
    if (StopSelectTextWithKeyboard(win)) {
        return;
    }
    if (!CanSelectTextWithKeyboard(win)) {
        return;
    }
    // only the highlighter works on a keyboard selection; other placements
    // take the pointer and end, as starting one ends this mode
    if (IsPlacingAnnotation(win) && win->annotPlacement.kind != AnnotPlacementKind::Highlighter) {
        CancelAnnotationPlacement(win);
    }
    PlaceInitialCaret(win);
    if (PageTextLen(win->AsFixed()->GetEngine(), win->textSelectPage) <= 0) {
        // no text to put a caret in: don't leave the user in a mode with no
        // feedback (scanned pages without OCR, blank pages)
        NotificationCreateArgs args;
        SetNotifWindow(args, win);
        args.msg = Tr("No text on this page");
        args.timeoutMs = 2000;
        args.groupId = kNotifTextSelectMode;
        ShowNotification(args);
        return;
    }
    win->textSelectModeActive = true;
    win->textSelectModeVisual = false;
    RestartCaretBlink(win);
    // caret is already on the visible page; only scroll if needed
    ScrollCaretIntoView(win);
    ShowModeNotification(win);
    RepaintTextSelect(win);
}

// how many lines fit on screen, used for PageUp / PageDown
static int LinesPerScreen(MainWindow* win) {
    Rect bar, glyph;
    int lineDy = CaretScreenRects(win, bar, glyph) ? glyph.dy : 0;
    if (lineDy <= 0) {
        return 10;
    }
    DisplayModel* dm = win->AsFixed();
    int n = dm->GetViewPort().dy / lineDy;
    return limitValue(n - 1, 1, 200);
}

// first / last glyph of the visual line the caret is on (Home / End)
static bool MoveToLineEdge(MainWindow* win, int dir) {
    DisplayModel* dm = win->AsFixed();
    Rect* coords = nullptr;
    int textLen = 0;
    dm->GetEngine()->GetTextForPage(win->textSelectPage, &textLen, &coords);
    if (textLen <= 0 || !coords) {
        return false;
    }
    bool trailing = false; // not used here: we want the line, not the caret side
    int ix = NearestGlyphWithBox(coords, textLen, win->textSelectGlyph, &trailing);
    if (ix < 0) {
        return false;
    }
    // glyphs of one visual line share a y band; a glyph whose center is more
    // than half a line height away is on another line
    int refY = coords[ix].y + (coords[ix].dy / 2);
    int slop = std::max(coords[ix].dy / 2, 2);
    int best = ix;
    for (int i = 0; i < textLen; i++) {
        if (!GlyphHasBox(coords, i)) {
            continue;
        }
        int cy = coords[i].y + (coords[i].dy / 2);
        if (std::abs(cy - refY) > slop) {
            continue;
        }
        if (dir < 0 ? i < best : i > best) {
            best = i;
        }
    }
    int newGlyph = dir < 0 ? best : best + 1; // the caret sits before its glyph
    if (newGlyph == win->textSelectGlyph) {
        return false;
    }
    win->textSelectGlyph = newGlyph;
    return true;
}

static bool MoveCaret(MainWindow* win, CaretMove move) {
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm->GetEngine();
    int page = win->textSelectPage;
    int glyph = win->textSelectGlyph;

    switch (move) {
        case CaretMove::Left:
        case CaretMove::Right:
        case CaretMove::WordLeft:
        case CaretMove::WordRight: {
            int dir = (move == CaretMove::Right || move == CaretMove::WordRight) ? 1 : -1;
            bool byWord = move == CaretMove::WordLeft || move == CaretMove::WordRight;
            TextSelectUnit unit = byWord ? TextSelectUnit::Word : TextSelectUnit::Glyph;
            if (!TextPosMoveBy(engine, page, glyph, unit, dir)) {
                return false;
            }
            break;
        }
        case CaretMove::Up:
        case CaretMove::Down: {
            int dir = move == CaretMove::Down ? 1 : -1;
            if (!TextPosMoveBy(engine, page, glyph, TextSelectUnit::Line, dir)) {
                return false;
            }
            break;
        }
        case CaretMove::PageUp:
        case CaretMove::PageDown: {
            int dir = move == CaretMove::PageDown ? 1 : -1;
            int n = LinesPerScreen(win);
            bool moved = false;
            for (int i = 0; i < n; i++) {
                if (!TextPosMoveBy(engine, page, glyph, TextSelectUnit::Line, dir)) {
                    break;
                }
                moved = true;
            }
            if (!moved) {
                return false;
            }
            break;
        }
        case CaretMove::LineStart:
        case CaretMove::LineEnd:
            return MoveToLineEdge(win, move == CaretMove::LineStart ? -1 : 1);
        case CaretMove::DocStart:
            page = 1;
            glyph = 0;
            break;
        case CaretMove::DocEnd:
            page = engine->PageCount();
            glyph = PageTextLen(engine, page);
            break;
    }
    if (page == win->textSelectPage && glyph == win->textSelectGlyph) {
        return false;
    }
    win->textSelectPage = page;
    win->textSelectGlyph = glyph;
    return true;
}

// the caret move for a key; false if the key doesn't move the caret
static bool CaretMoveForKey(int key, bool ctrl, CaretMove* out) {
    switch (key) {
        case VK_LEFT:
            // Ctrl + Left / Right moves by word, like in a text editor
            *out = ctrl ? CaretMove::WordLeft : CaretMove::Left;
            return true;
        case VK_RIGHT:
            *out = ctrl ? CaretMove::WordRight : CaretMove::Right;
            return true;
        case VK_UP:
            *out = CaretMove::Up;
            return true;
        case VK_DOWN:
            *out = CaretMove::Down;
            return true;
        case VK_PRIOR:
            *out = CaretMove::PageUp;
            return true;
        case VK_NEXT:
            *out = CaretMove::PageDown;
            return true;
        case VK_HOME:
            *out = ctrl ? CaretMove::DocStart : CaretMove::LineStart;
            return true;
        case VK_END:
            *out = ctrl ? CaretMove::DocEnd : CaretMove::LineEnd;
            return true;
    }
    return false;
}

// Move the caret, extending the selection when selecting. False if keyboard
// selection isn't on (it is stopped when it can no longer continue).
static bool MoveTextCaret(MainWindow* win, CaretMove move, bool shift) {
    if (!SelectTextWithKeyboardActive(win)) {
        return false;
    }
    if (!CanSelectTextWithKeyboard(win)) {
        StopSelectTextWithKeyboard(win);
        return false;
    }
    bool selecting = shift || win->textSelectModeVisual;
    if (!selecting) {
        // a finished selection under the highlighter becomes a highlight before
        // the caret moves on; otherwise a plain move just drops it
        CommitHighlighterSelection(win);
        win->textSelectAnchorPage = win->textSelectPage;
        win->textSelectAnchorGlyph = win->textSelectGlyph;
    }
    if (MoveCaret(win, move)) {
        if (!selecting) {
            win->textSelectAnchorPage = win->textSelectPage;
            win->textSelectAnchorGlyph = win->textSelectGlyph;
        }
        ApplySelection(win, selecting);
        ScrollCaretIntoView(win);
    }
    RestartCaretBlink(win);
    RepaintTextSelect(win);
    return true;
}

// Movement keys, handled before they can scroll the view. Returns true if the
// key was consumed.
#if defined(SUMATRA_NG)
bool SelectTextWithKeyboardOnKeyDown(MainWindow* win, int key, bool ctrl, bool shift, bool alt) {
#else
bool SelectTextWithKeyboardOnKeyDown(MainWindow* win, int key) {
    bool ctrl = IsCtrlPressed();
    bool shift = IsShiftPressed();
    bool alt = IsAltPressed();
#endif
    CaretMove move;
    if (alt || !CaretMoveForKey(key, ctrl, &move)) {
        return false;
    }
    return MoveTextCaret(win, move, shift);
}

struct CaretCmd {
    int cmdId;
    CaretMove move;
    // what the matching key does outside keyboard selection
    int fallbackCmdId;
};

static const CaretCmd gCaretCmds[] = {
    {CmdCaretUp, CaretMove::Up, CmdScrollUp},
    {CmdCaretDown, CaretMove::Down, CmdScrollDown},
    {CmdCaretLeft, CaretMove::Left, CmdScrollLeft},
    {CmdCaretRight, CaretMove::Right, CmdScrollRight},
    {CmdCaretWordLeft, CaretMove::WordLeft, CmdScrollLeft},
    {CmdCaretWordRight, CaretMove::WordRight, CmdScrollRight},
    {CmdCaretLineStart, CaretMove::LineStart, CmdGoToFirstPage},
    {CmdCaretLineEnd, CaretMove::LineEnd, CmdGoToLastPage},
    {CmdCaretPageUp, CaretMove::PageUp, CmdScrollUpPage},
    {CmdCaretPageDown, CaretMove::PageDown, CmdScrollDownPage},
    {CmdCaretDocStart, CaretMove::DocStart, CmdGoToFirstPage},
    {CmdCaretDocEnd, CaretMove::DocEnd, CmdGoToLastPage},
};

// A CmdCaret* command moves the keyboard selection caret like the matching key
// (#6539). Outside keyboard selection it returns the command that key runs
// there, so one binding (Ctrl+n as Down) works in both. 0 when handled.
int RunCaretCmd(MainWindow* win, int cmdId, bool shift) {
    for (const CaretCmd& c : gCaretCmds) {
        if (c.cmdId != cmdId) {
            continue;
        }
        if (MoveTextCaret(win, c.move, shift)) {
            return 0;
        }
        return c.fallbackCmdId;
    }
    return 0;
}

// A find landed on a match: move the caret there, like Emacs isearch (#6541).
// Forward ends at the match's end, backward at its start. In visual mode the
// selection grows to the match, otherwise the match becomes the selection.
void SelectTextWithKeyboardOnFindResult(MainWindow* win, TextSearch* ts) {
    if (!SelectTextWithKeyboardActive(win) || !ts || ts->startPage < 1 || ts->endPage < 1) {
        return;
    }
    int loPage = ts->startPage, loGlyph = ts->startGlyph;
    int hiPage = ts->endPage, hiGlyph = ts->endGlyph;
    if (loPage > hiPage || (loPage == hiPage && loGlyph > hiGlyph)) {
        std::swap(loPage, hiPage);
        std::swap(loGlyph, hiGlyph);
    }
    bool forward = ts->forward;
    if (!win->textSelectModeVisual) {
        win->textSelectAnchorPage = forward ? loPage : hiPage;
        win->textSelectAnchorGlyph = forward ? loGlyph : hiGlyph;
    }
    win->textSelectPage = forward ? hiPage : loPage;
    win->textSelectGlyph = forward ? hiGlyph : loGlyph;
    ApplySelection(win, true);
    RestartCaretBlink(win);
    RepaintTextSelect(win);
}

bool TextSelectingActive(MainWindow* win) {
    return SelectTextWithKeyboardActive(win) && win->textSelectModeVisual;
}

// Start / stop selecting at the caret ('v', CmdToggleTextSelecting). Does
// nothing outside keyboard selection.
void ToggleTextSelecting(MainWindow* win) {
    if (!SelectTextWithKeyboardActive(win)) {
        return;
    }
    if (win->textSelectModeVisual) {
        CommitHighlighterSelection(win);
        win->textSelectModeVisual = false;
    } else {
        win->textSelectModeVisual = true;
        // start selecting from where the caret is now
        win->textSelectAnchorPage = win->textSelectPage;
        win->textSelectAnchorGlyph = win->textSelectGlyph;
    }
    ShowModeNotification(win);
    RepaintTextSelect(win);
}

// 'v' toggles visual mode, 'y' copies and exits. Returns true if consumed.
bool SelectTextWithKeyboardOnChar(MainWindow* win, int key) {
    if (!SelectTextWithKeyboardActive(win)) {
        return false;
    }
    if (key == 'v' || key == 'V') {
        ToggleTextSelecting(win);
        return true;
    }
    if (key == 'y' || key == 'Y') {
        // with only a caret there is nothing to copy
        WindowTab* tab = win->CurrentTab();
        if (tab && tab->selectionOnPage) {
            CopySelectionToClipboard(win);
        }
        StopSelectTextWithKeyboard(win);
        return true;
    }
    return false;
}

// Is there a text selection the CmdExtendSelection* commands can grow?
bool CanExtendTextSelection(MainWindow* win) {
    if (!CanSelectTextWithKeyboard(win)) {
        return false;
    }
    if (SelectTextWithKeyboardActive(win)) {
        // the caret is the selection's free end, there is always one to move
        return true;
    }
    TextSelection* ts = win->AsFixed()->textSelection;
    return ts && len(ts->result) > 0;
}

// Grow (or shrink) the current selection by one character / word, for the
// CmdExtendSelection* commands. The point of these is to keep working on a
// selection started with the mouse (discussion #5922), so the plain case is
// moving the selection's free end. When keyboard selection mode is on the caret
// is that free end, so move it instead - otherwise the caret and the selection
// would drift apart.
bool ExtendTextSelection(MainWindow* win, TextSelectUnit unit, int dir) {
    if (!CanExtendTextSelection(win)) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (SelectTextWithKeyboardActive(win)) {
        int page = win->textSelectPage;
        int glyph = win->textSelectGlyph;
        if (!TextPosMoveBy(dm->GetEngine(), page, glyph, unit, dir)) {
            return false;
        }
        win->textSelectPage = page;
        win->textSelectGlyph = glyph;
        ApplySelection(win, true);
        ScrollCaretIntoView(win);
        RestartCaretBlink(win);
        RepaintTextSelect(win);
        return true;
    }
    if (!dm->textSelection->ExtendBy(unit, dir)) {
        return false;
    }
    UpdateTextSelection(win, false);
    RepaintTextSelect(win);
    return true;
}

static TempStr SelectTextKeyboardResult(MainWindow* win) {
    str::Builder out;
    if (!win) {
        out.Append(StrL("NOTREADY no-window\n"));
        return ToStrTemp(out);
    }
    DisplayModel* dm = win->AsFixed();
    int nSelRects = (dm && dm->textSelection) ? len(dm->textSelection->result) : 0;
    out.Append(fmt("active=%d visual=%d canSelect=%d page=%d glyph=%d anchorPage=%d anchorGlyph=%d selRects=%d\n",
                   win->textSelectModeActive ? 1 : 0, win->textSelectModeVisual ? 1 : 0,
                   CanSelectTextWithKeyboard(win) ? 1 : 0, win->textSelectPage, win->textSelectGlyph,
                   win->textSelectAnchorPage, win->textSelectAnchorGlyph, nSelRects));
    Rect caret;
    if (CaretScreenRect(win, caret)) {
        out.Append(fmt("caret=%d,%d,%d,%d\n", caret.x, caret.y, caret.dx, caret.dy));
    }
    if (nSelRects > 0) {
        bool isTextOnly = false;
        TempStr sel = GetSelectedTextTemp(win->CurrentTab(), StrL("\n"), isTextOnly);
        out.Append(fmt("text=%s\n", sel));
    }
    return ToStrTemp(out);
}

#if defined(SUMATRA_NG)
TempStr SelectTextKeyboardResultTemp(MainWindow* win) {
    return SelectTextKeyboardResult(win);
}
#else
TempStr SelectTextKeyboardResultTemp(int* exitCodeOut) {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    *exitCodeOut = win ? 0 : 2;
    return SelectTextKeyboardResult(win);
}
#endif

// A thin inverted bar the size of one character is hard to find on a page of
// text, so the caret is deliberately louder than a text-editor one. In cursor
// mode a full-width translucent white band marks the line the caret is on, so
// the eye lands on the right line at a glance, and a blinking blue bar (no
// printed text is that color, so it reads as UI rather than content) marks the
// exact position within it, overhanging the line above and below. In selection
// mode the selection highlight already shows where we are, so only the bar
// draws. The band doesn't blink, so the caret's line stays marked between blinks.
constexpr Color kCaretBarCol = MkRgb(0x19, 0x76, 0xd2);
constexpr Color kCaretBandCol = kColWhite;
constexpr u8 kCaretBandAlpha = 90;

template <typename GetClip, typename PaintBand, typename PaintBar>
static void PaintTextCaret(MainWindow* win, GetClip getClip, PaintBand paintBand, PaintBar paintBar) {
    if (!SelectTextWithKeyboardActive(win)) {
        return;
    }
    Rect bar, glyph;
    if (!CaretScreenRects(win, bar, glyph)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    bool selecting = win->textSelectModeVisual || (dm && dm->textSelection && len(dm->textSelection->result) > 0);
    Rect clipRc = getClip(dm);
    if (!selecting) {
        Rect band{clipRc.x, glyph.y, clipRc.dx, glyph.dy};
        Rect vis = clipRc.Intersect(band);
        if (!vis.IsEmpty()) {
            Vec<Rect> rects;
            VecAppend(rects, vis);
            paintBand(clipRc, rects);
        }
    }
    if (!win->textSelectCaretVisible || clipRc.Intersect(bar).IsEmpty()) {
        return;
    }
    paintBar(bar);
}

#if defined(SUMATRA_NG)
void PaintKeyboardTextCaret(MainWindow* win, gp::PaintCtx* ctx) {
    auto getClip = [](DisplayModel* dm) { return Rect(Point(), dm->GetViewPort().Size()); };
    auto paintBand = [ctx](Rect clip, Vec<Rect>& rects) {
        PaintTransparentRectangles(ctx, clip, rects, kCaretBandCol, kCaretBandAlpha, 1, false);
    };
    auto paintBar = [ctx](Rect bar) { CanvasFillRects(ctx, &bar, 1, kCaretBarCol, 255, 0); };
    PaintTextCaret(win, getClip, paintBand, paintBar);
}
#else
void PaintKeyboardTextCaret(MainWindow* win, Gfx* gfx) {
    auto getClip = [win](DisplayModel*) { return win->canvasRc; };
    auto paintBand = [gfx](Rect clip, Vec<Rect>& rects) {
        PaintTransparentRectangles(gfx, clip, rects, kCaretBandCol, kCaretBandAlpha, 1, false);
    };
    auto paintBar = [gfx](Rect bar) { gfx->FillRect(bar, kCaretBarCol); };
    PaintTextCaret(win, getClip, paintBand, paintBar);
}
#endif
