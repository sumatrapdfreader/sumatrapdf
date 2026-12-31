/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/WinDynCalls.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/Pixmap.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Commands.h"
#include "Accelerators.h"
#include "SvgIcons.h"
#include "SearchAndDDE.h"
#include "FindBar.h"
#include "FilterHighlightDraw.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "FindWindow.h"
#include "AppHelpersCommon.h"
#include "FindWindowCommon.h"
#include "PdfToolsCommon.h"

constexpr int kFindWinMinEditDx = 48;

struct FindWindowWnd;

struct DeferredGoToFindMatchData {
    MainWindow* win = nullptr;
    FindWindowWnd* findWindow = nullptr;
    int startPage = 0;
    int startGlyph = 0;
    int endPage = 0;
    int endGlyph = 0;
    LONG epoch = 0;
};

// list model backed live by win->findMatches (the snippet for each match)
struct FindResultsModel : ListBoxModel {
    MainWindow* win = nullptr;
    explicit FindResultsModel(MainWindow* win) { this->win = win; }
    int ItemsCount() override { return len(win->findMatches); }
    Str Item(int i) override { return win->findMatches[i].snippet; }
};

struct FindWindowWnd : WindowBase {
    MainWindow* win = nullptr;
    DropDown* edit = nullptr;
    Edit* editPages = nullptr; // optional page range, e.g. "10-25" (issue #5694)
    VirtText* pagesLabel = nullptr;
    VirtText* pagesHint = nullptr;
    // the status text, the buttons and the results list are virtual controls;
    // the search fields are HWND children. Owned by `layout` once built
    VirtText* status = nullptr;
    MinDxBox* statusBox = nullptr;
    MinDxBox* pagesBox = nullptr;
    HBox* toolsLayout = nullptr;
    Wrap* headerLayout = nullptr;
    Spacer* editGap = nullptr;
    Wrap* pagesRow = nullptr;
    Spacer* headerPagesGap = nullptr;
    Spacer* pagesResultsGap = nullptr;
    Padding* rootPadding = nullptr;
    int layoutDpi = 96;
    bool docked = false;
    VirtIconButton* btns[8]{};
    VirtListBox* results = nullptr;
    StrVec filterWords; // search term(s) to highlight in snippets
    Vec<u8> hlScratch;  // reused highlight mask for DrawMaybeHighlightedText
    // coalesce rapid list selections: only the latest deferred navigation runs
    AtomicInt pendingNavEpoch = 0;
    // the match the list was selected on, saved before win->findMatches is
    // rebuilt. The list is sorted by page while the scan wraps around, so a
    // later batch inserts rows *above* the selection; restoring by match
    // identity keeps the selection on the same result instead of the same row.
    // One-shot: RefreshResults consumes and clears it. <= 0: nothing saved
    int savedSelPage = -1;
    int savedSelGlyph = -1;
    // programmatic SetText must not kick find-as-you-type (CLI -search restore)
    bool suppressTextChanged = false;

    FindWindowWnd() = default;
    ~FindWindowWnd() override;

    bool Create(MainWindow* win);
    void CreateButtons();
    void UpdateButtonIcons(int dpi = 0);
    void BuildLayout();
    void Layout();
    void RedrawAfterLayout();
    void UpdateDpi(int dpi);
    bool UpdateStatusWidth(int totalHits, bool capped);
    void SavePos();
    void RefreshResults(bool allowNavigation = true);
    void UpdateTheme() override;
    void ApplyDarkMode() override;

    void OnTextChanged();
    void OnHistoryCommitted();
    void DrawResultItem(VirtListBox::DrawItemEvent* ev);
    void OnResultSelected();
    void SaveSelectedMatch();
    bool MoveResultSelection(WPARAM vkey);
    void FindNextOrPrev(bool forward);

    void OnSize(WindowBase::SizeEvent* ev);
    void OnDpiChanged(WindowBase::DpiChangedEvent* ev);
    void OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev);
    void OnClose(WindowBase::CloseEvent* ev);
    void OnKeyDown(KeyEvent* ev);
    void OnCommand(WindowBase::CommandEvent* ev);
};

static void DeferredGoToFindMatch(DeferredGoToFindMatchData* d) {
    AutoDelete del(d);
    // the find window can be closed or replaced while the window lives on
    if (!IsMainWindowValidAndNotClosing(d->win) || !d->findWindow || d->findWindow != d->win->findWindow) {
        return;
    }
    if (d->epoch != d->findWindow->pendingNavEpoch) {
        return;
    }
    GoToFindMatch(d->win, d->startPage, d->startGlyph, d->endPage, d->endGlyph);
}

// append a command's keyboard shortcut to its tooltip, e.g. "Find Next (F3)"
TempStr AppendCmdAccel(Str base, int cmd) {
    TempStr accel = AppendAccelKeyToMenuStringTemp({}, cmd);
    if (len(accel) == 0) {
        return base;
    }
    return str::JoinTemp(base, fmt(" (%s)", Str(accel.s + 1, len(accel) - 1))); // +1 skips the leading \t
}

static TempStr FindWindowButtonTooltip(int cmd) {
    switch (cmd) {
        case CmdFindPrev:
            return AppendCmdAccel(Tr("Find Previous"), cmd);
        case CmdFindNext:
            return AppendCmdAccel(Tr("Find Next"), cmd);
        case CmdFindToggleMatchCase:
            return AppendCmdAccel(Tr("Match Case"), cmd);
        case CmdFindToggleWildcards:
            return AppendCmdAccel(Tr("Use Wildcards"), cmd);
        case CmdFindToggleMatchWholeWord:
            return AppendCmdAccel(Tr("Match Whole Word"), cmd);
        case CmdFindSidebar:
            return AppendCmdAccel(Tr("Dock to sidebar"), cmd);
        case kFindBarPinCmdId:
            return Tr("Open in a window");
        case kFindWinCloseCmdId:
            return Tr("Close");
        case kFindWinPinCmdId:
            return Tr("Dock to toolbar");
    }
    return {};
}

FindWindowWnd::~FindWindowWnd() {
    // edit, status, buttons and results are owned by `layout` (deleted in ~WindowBase)
}

// the pixmaps belong to the icon cache, which re-renders them for the current
// theme and size
// the window's buttons, in order; btns[], the icons and these must line up
constexpr int kFindWinBtnCmds[] = {
    CmdFindPrev,    CmdFindNext,      CmdFindToggleMatchCase, CmdFindToggleMatchWholeWord, CmdFindToggleWildcards,
    CmdFindSidebar, kFindWinPinCmdId, kFindWinCloseCmdId};
constexpr int kFindWinBtnCount = dimof(kFindWinBtnCmds);
static_assert(dimof(FindWindowWnd::btns) == kFindWinBtnCount);

void FindWindowWnd::UpdateButtonIcons(int dpi) {
    static const char* icons[] = {gIconChevronUp,
                                  gIconChevronDown,
                                  gIconMatchCase,
                                  gIconMatchWholeWord,
                                  gIconWildcards,
                                  gIconSidebar,
                                  gIconArrowsDiagonalMinimize,
                                  gIconClose};
    if (dpi <= 0) {
        dpi = GetDpi();
    }
    int isz = RoundUp(DpiScaleByDpi(dpi, 16), 4);
    static_assert(dimof(icons) == kFindWinBtnCount);
    for (int i = 0; i < kFindWinBtnCount; i++) {
        if (btns[i]) {
            const char* icon = btns[i]->id == kFindBarPinCmdId ? gIconArrowsDiagonal : icons[i];
            btns[i]->pixmap = GetCachedPixmapForSvg(Str(icon), isz, isz);
        }
    }
}

static void FindWindowButtonClicked(FindWindowWnd* w, VirtMouseEvent* ev) {
    auto* btn = (VirtIconButton*)ev->target;
    WindowBase::CommandEvent ce;
    ce.w = w;
    ce.wparam = (WPARAM)btn->id;
    w->OnCommand(&ce);
}

void FindWindowWnd::CreateButtons() {
    const int* cmds = kFindWinBtnCmds;
    int pad = DpiScale(4);
    for (int i = 0; i < kFindWinBtnCount; i++) {
        auto* b = new FindIconButton();
        b->id = cmds[i];
        if (docked && b->id == CmdFindSidebar) {
            b->id = kFindBarPinCmdId;
        }
        if (cmds[i] == kFindWinCloseCmdId) {
            b->SetIsVisible(docked);
        }
        b->padding = Insets{pad, pad, pad, pad};
        b->SetTooltip(FindWindowButtonTooltip(b->id));
        b->onClick = MkFunc1(FindWindowButtonClicked, this);
        btns[i] = b;
    }
    UpdateButtonIcons();
}

// Destination rect: saved position, or a default size near the top-right of
// the frame. CreateCustom uses this so the hwnd is born on the right monitor;
// CW_USEDEFAULT parks a hidden popup on the primary and Per-Monitor V2 then
// sends WM_DPICHANGED at the primary's DPI before our children exist (#5998).
static Rect FindWindowPlacementRect(MainWindow* win) {
    Rect r = SavedFindWindowPos(win);
    if (r.IsEmpty()) {
        Rect fr = HwndWindowRect(win->hwndFrame);
        int dpi = DpiGetForHwnd(win->hwndFrame);
        int dx = DpiScaleByDpi(dpi, 520);
        int dy = DpiScaleByDpi(dpi, 360);
        r = {fr.x + fr.dx - dx - DpiScaleByDpi(dpi, 40), fr.y + DpiScaleByDpi(dpi, 80), dx, dy};
    }
    return ShiftRectToWorkArea(r, win->hwndFrame, true);
}

bool FindWindowWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    docked = FindInSidebar(win);

    auto colBg = ThemeWindowControlBackgroundColor();
    auto colTxt = ThemeWindowTextColor();

    {
        CreateCustomArgs args;
        args.visible = false;
        args.title = Tr("Find");
        // WS_CLIPCHILDREN neutralizes CS_PARENTDC of the standard controls
        // (their DCs get clipped to the control, not to this window), so e.g.
        // the results listbox can't paint its partially visible bottom row
        // below itself onto this window
        args.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
        args.exStyle = WS_EX_TOOLWINDOW; // small caption, off the taskbar
        args.isRtl = IsUIRtl();
        args.pos = FindWindowPlacementRect(win);
        if (docked) {
            args.parent = win->hwndFrame;
            args.style = WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_BORDER;
            args.exStyle = 0;
            args.pos = Rect(0, 0, DpiScale(kFindSidebarDx), DpiScale(400));
        }
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }
    if (!docked) {
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)win->hwndFrame);
    }
    SetColors(colTxt, colBg);
    DarkModeApplyToTitleBar(hwnd);

    {
        DropDown::CreateArgs args;
        args.parent = hwnd;
        args.font = GetAppFont();
        args.isRtl = IsUIRtl();
        args.isEditable = true;
        edit = new DropDown();
        edit->SetColors(colTxt, colBg);
        edit->Create(args);
        CbSetCueBanner(edit, Tr("Find"));
        edit->onTextChanged = MkMethod0<FindWindowWnd, &FindWindowWnd::OnTextChanged>(this);
        edit->onCloseUp = MkMethod0<FindWindowWnd, &FindWindowWnd::OnHistoryCommitted>(this);
        ApplyFindHistory(win, edit);
    }

    {
        Edit::CreateArgs args;
        args.parent = hwnd;
        args.isMultiLine = false;
        args.withBorder = true;
        // Page ranges read left-to-right even in an RTL window (#6785).
        args.alignRight = IsUIRtl();
        args.font = GetAppFont();
        editPages = new Edit();
        editPages->SetColors(colTxt, colBg);
        editPages->Create(args);
        editPages->onTextChanged = MkMethod0<FindWindowWnd, &FindWindowWnd::OnTextChanged>(this);
    }

    PlatformFont* platformFont = GetAppFont();

    pagesLabel = NewVirtText({
        .s = Tr("Pages"),
        .font = platformFont,
        .isRtl = IsUIRtl(),
    });
    pagesHint = NewVirtText({
        .s = PageRangeHintTemp(),
        .font = platformFont,
        .textColor = ThemeWindowTextDisabledColor(),
        .isRtl = IsUIRtl(),
    });

    status = NewVirtText({
        .font = platformFont,
        .isRtl = IsUIRtl(),
        // single line, vertically centered (what SS_CENTERIMAGE used to do)
        .ellipsis = true,
    });

    CreateButtons();

    {
        auto* c = new VirtListBox(IsUIRtl());
        c->dpi = GetDpi();
        c->font = platformFont;
        c->onDrawItem = MkMethod1<FindWindowWnd, VirtListBox::DrawItemEvent*, &FindWindowWnd::DrawResultItem>(this);
        c->onSelectionChanged = MkMethod0<FindWindowWnd, &FindWindowWnd::OnResultSelected>(this);
        c->onDoubleClick = MkFunc1(+[](FindWindowWnd* w, Point) { w->OnResultSelected(); }, this);
        c->SetModel(new FindResultsModel(win));
        results = c;
    }

    BuildLayout();

    DarkModeApplyToPopupWindow(hwnd);
    return true;
}

void FindWindowWnd::BuildLayout() {
    int pad = DpiScale(kFindWinPadding);
    int gap = DpiScale(kFindWinGap);
    // cap preferred width at the min so Wrap decides the break from the min
    // edit width, not the typed text (a long query would otherwise always wrap)
    int minEditDx = DpiScale(kFindWinMinEditDx);
    edit->idealDx = minEditDx;
    edit->maxDx = minEditDx;
    int pagesDx = DpiScale(160);
    editPages->idealDx = pagesDx;
    editPages->maxDx = pagesDx;

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    statusBox = new MinDxBox(status, FindStatusDx(status->font, 0, false));
    auto* header = new Wrap();
    headerLayout = header;
    header->alignCross = CrossAxisAlign::CrossCenter;
    header->colGap = gap;
    header->rowGap = gap;
    header->rtl = IsUIRtl();
    if (docked) {
        // A change in the hit count must never squeeze the sidebar edit (#6805).
        vbox->AddChild(edit);
        editGap = new Spacer(0, gap);
        vbox->AddChild(editGap);
        header->AddChild(statusBox);
        for (auto* b : btns) {
            header->AddChild(b);
        }
    } else {
        // In the resizable window the tools wrap as a unit below the edit.
        toolsLayout = new HBox();
        toolsLayout->alignCross = CrossAxisAlign::CrossCenter;
        toolsLayout->rtl = IsUIRtl();
        toolsLayout->gap = status->font->averageCharWidth;
        toolsLayout->AddChild(statusBox);
        for (auto* b : btns) {
            toolsLayout->AddChild(b);
        }
        header->AddChild(edit, 1);
        header->AddChild(toolsLayout);
    }
    vbox->AddChild(header);

    pagesRow = new Wrap();
    pagesRow->colGap = gap;
    pagesRow->rowGap = gap;
    pagesRow->alignCross = CrossAxisAlign::CrossCenter;
    pagesRow->rtl = IsUIRtl();
    pagesRow->AddChild(pagesLabel);
    pagesBox = new MinDxBox(editPages, pagesDx);
    pagesRow->AddChild(pagesBox, docked ? 1 : 0);
    pagesRow->AddChild(pagesHint);

    headerPagesGap = new Spacer(0, gap);
    vbox->AddChild(headerPagesGap);
    vbox->AddChild(pagesRow);
    pagesResultsGap = new Spacer(0, pad);
    vbox->AddChild(pagesResultsGap);
    vbox->AddChild(results, 1);

    rootPadding = new Padding(vbox, Insets{pad, pad, pad, pad});
    layout = rootPadding;
    layoutDpi = DpiGet();
}

void FindWindowWnd::UpdateDpi(int dpi) {
    if (dpi <= 0 || dpi == layoutDpi) {
        return;
    }
    // WM_DPICHANGED can arrive during CreateCustom, before the child controls
    // exist (a hidden WS_CAPTION popup is parked on the primary, #5998).
    // Layout() already ignores WM_SIZE then.
    if (!layout || !edit || !editPages) {
        return;
    }
    PlatformFont* appFont = GetAppFontForDpi(dpi);
    edit->SetFont(appFont);
    editPages->SetFont(appFont);
    pagesLabel->font = appFont;
    pagesHint->font = appFont;
    status->font = appFont;
    results->font = appFont;
    results->dpi = dpi;

    int pad = DpiScaleByDpi(dpi, kFindWinPadding);
    int gap = DpiScaleByDpi(dpi, kFindWinGap);
    int minEditDx = DpiScaleByDpi(dpi, kFindWinMinEditDx);
    edit->idealDx = minEditDx;
    edit->maxDx = minEditDx;
    int pagesDx = DpiScaleByDpi(dpi, 160);
    editPages->idealDx = pagesDx;
    editPages->maxDx = pagesDx;
    pagesBox->dx = pagesDx;
    if (docked) {
        editGap->dy = gap;
    } else {
        toolsLayout->gap = appFont->averageCharWidth;
    }
    headerLayout->colGap = gap;
    headerLayout->rowGap = gap;
    pagesRow->colGap = gap;
    pagesRow->rowGap = gap;
    headerPagesGap->dy = gap;
    pagesResultsGap->dy = pad;
    rootPadding->insets = Insets{pad, pad, pad, pad};
    statusBox->dx = MulDiv(statusBox->dx, dpi, layoutDpi);
    int buttonPad = DpiScaleByDpi(dpi, 4);
    for (VirtIconButton* button : btns) {
        if (button) {
            button->padding = Insets{buttonPad, buttonPad, buttonPad, buttonPad};
        }
    }
    layoutDpi = dpi;
    UpdateButtonIcons(dpi);
    Layout();
}

bool FindWindowWnd::UpdateStatusWidth(int totalHits, bool capped) {
    if (!statusBox || totalHits < 0) {
        return false;
    }
    int dx = FindStatusDx(status->font, totalHits, capped);
    if (statusBox->dx == dx) {
        return false;
    }
    statusBox->dx = dx;
    return true;
}

void FindWindowWnd::Layout() {
    // a WS_CAPTION/WS_THICKFRAME window gets WM_SIZE during CreateCustom, before
    // the child controls exist; ignore layout until they're created
    if (!layout) {
        return;
    }
    for (auto* b : btns) {
        if (b->id == CmdFindToggleWildcards) {
            b->SetIsVisible(win->AsFixed() != nullptr);
        }
    }
    DoLayout();
    RedrawAfterLayout();
}

void FindWindowWnd::RedrawAfterLayout() {
    // Erase any area the list just vacated (#5796). When the page range
    // moves, its one-pixel frame needs WM_NCPAINT too (#6785, #6825).
    HwndInvalidate(hwnd, true);
    if (editPages && editPages->hwnd) {
        RedrawWindow(editPages->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
}

void FindWindowWnd::RefreshResults(bool allowNavigation) {
    if (!results) {
        return;
    }
    // rebuild the highlight terms from the current search text
    filterWords.Reset();
    Str term = win->findCountText;
    if (len(term) == 0) {
        term = win->findEdit ? win->findEdit->GetTextTemp() : TempStr{};
    }
    filterWords.AppendNonEmpty(term);
    results->SetModel(results->model); // the model is live; re-read it
    // keep a result selected so it's visible as you type and Next/Prev have a
    // sensible starting point.
    int sel = -1;
    if (savedSelPage > 0) {
        // the list was re-sorted (or grew at the front) under an existing
        // selection: stay on that match, not on that row number
        sel = FindMatchIndex(win, savedSelPage, savedSelGlyph);
        savedSelPage = -1;
        savedSelGlyph = -1;
    }
    if (sel < 0) {
        sel = FindCurrentMatchIndex(win);
    }
    if (sel >= 0) {
        // the document already sits on a match (find-as-you-type found it): just
        // mirror it in the list, no navigation
        results->SetCurrentSelection(sel);
    } else if (len(win->findMatches) > 0) {
        // find-as-you-type gave up (it self-cancels for matches on far pages),
        // so the document isn't on a match. Drive selection + navigation off the
        // full count instead: go to the first match at/after the current page,
        // like find-as-you-type would have.
        sel = FindFirstMatchFromPage(win);
        results->SetCurrentSelection(sel);
        // streamed partial updates must not navigate: OnResultSelected joins
        // the in-flight count worker (GoToFindMatch), which would cancel the
        // very scan that's producing these results
        if (allowNavigation) {
            OnResultSelected();
        }
    }
}

void FindWindowWnd::DrawResultItem(VirtListBox::DrawItemEvent* ev) {
    VirtListBox* lb = ev->listBox;
    if (ev->itemIndex < 0 || ev->itemIndex >= len(win->findMatches)) {
        return;
    }
    Gfx* gfx = ev->gfx;
    Rect rc = ev->itemRect;

    // clip the whole row so a partially visible last item (LBS_NOINTEGRALHEIGHT)
    // and highlight fill cannot paint outside the item / list client (#5796)
    gfx->PushClip(rc);

    Color colBg = lb->GetColor(kColListBg);
    Color colText = lb->GetColor(kColListText);
    if (IsSpecialColor(colBg)) {
        colBg = GetSysColor(COLOR_WINDOW);
    }
    if (IsSpecialColor(colText)) {
        colText = GetSysColor(COLOR_WINDOWTEXT);
    }

    if (ev->selected) {
        colBg = AccentColor(colBg, 30);
    }
    gfx->FillRect(rc, colBg);

    int pad = DpiScale(6);
    Rect rcText = rc;
    rcText.x += pad;
    rcText.dx -= 2 * pad;

    // Fixed-width page column (room for multi-digit labels) so the trailing edge
    // stays stable while the window is resized; long snippets ellipsize into it
    // instead of fighting a per-row measured width (#5692 / #5796).
    const FindMatch& fm = win->findMatches[ev->itemIndex];
    // ctrl is null between closing a document and loading the next one in the tab
    TempStr pageStr = win->ctrl ? fmt("%s", win->ctrl->GetPageLabelTemp(fm.startPage)) : TempStr{};
    int pageGap = DpiScale(10);
    int pageColDx = DpiScale(40);
    Size pageSize = gfx->MeasureText(pageStr, lb->font);
    pageColDx = std::max(pageSize.dx + DpiScale(4), pageColDx);
    bool rtl = lb->isRtl;
    Rect rcSnippet = rcText;
    Rect rcPage = VirtListBox::TakeColumn(rcSnippet, pageColDx, pageGap, rtl);
    if (rcSnippet.dx > 0) {
        u32 drawFmt = gfxTextEllipsis | gfxTextVCenter | (rtl ? gfxTextRight | gfxTextRtl : gfxTextLeft);
        // clip snippet drawing so match highlights cannot bleed into the page
        // number column when the floating window is narrow (issue #5736); it
        // nests, so the outer row clip stays in effect afterwards
        gfx->PushClip(rcSnippet);
        StrVec hit;
        hit.AppendNonEmpty(fm.wildcardHit);
        DrawMaybeHighlightedText(gfx, rcSnippet, fm.snippet, fm.wildcardHit ? hit : filterWords, hlScratch, colBg,
                                 win->findMatchWholeWord, drawFmt, lb->font, colText);
        gfx->PopClip();
    }

    // repaint the page column on top in case a prior draw left stray pixels
    gfx->FillRect(rcPage, colBg);
    u32 pageFmt = gfxTextEllipsis | gfxTextVCenter | (rtl ? gfxTextLeft : gfxTextRight);
    gfx->DrawText(pageStr, rcPage, pageFmt, lb->font, AccentColor(colText, 80));

    gfx->PopClip();
}

void FindWindowWnd::OnResultSelected() {
    int idx = results ? results->GetCurrentSelection() : -1;
    if (idx < 0 || idx >= len(win->findMatches)) {
        return;
    }
    const FindMatch& fm = win->findMatches[idx];
    if (win->ctrl && win->ctrl->CanFindInPage() && idx == win->browserFindCurrent) {
        return; // already on this match
    }
    DisplayModel* dm = win->AsFixed();
    if (dm && dm->textSearch && dm->textSearch->result.len > 0 && dm->textSearch->startPage == fm.startPage &&
        dm->textSearch->startGlyph == fm.startGlyph) {
        return; // already on this match
    }
    // defer document navigation so the results list can scroll/repaint first
    // (issue #5692). Coalesce rapid F3 / arrow presses to the latest selection.
    auto* data = new DeferredGoToFindMatchData;
    data->win = win;
    data->findWindow = this;
    data->startPage = fm.startPage;
    data->startGlyph = fm.startGlyph;
    data->endPage = fm.endPage;
    data->endGlyph = fm.endGlyph;
    data->epoch = AtomicIntInc(&pendingNavEpoch);
    uitask::Post(MkFunc0<DeferredGoToFindMatchData>(DeferredGoToFindMatch, data), "GoToFindMatch");
}

// remember which match the list is on, by identity rather than by row, so the
// next RefreshResults can restore it after the list is re-sorted or grows at
// the front. Called before win->findMatches is rebuilt
void FindWindowWnd::SaveSelectedMatch() {
    savedSelPage = -1;
    savedSelGlyph = -1;
    int idx = results ? results->GetCurrentSelection() : -1;
    if (idx < 0 || idx >= len(win->findMatches)) {
        return;
    }
    const FindMatch& fm = win->findMatches[idx];
    savedSelPage = fm.startPage;
    savedSelGlyph = fm.startGlyph;
}

// move the results-list selection (keyboard arrows or the Next/Prev buttons)
// while focus stays in the search edit, navigating to the newly selected match.
// Returns false (not handled) when there are no results, so the caller can fall
// back to a normal document search.
bool FindWindowWnd::MoveResultSelection(WPARAM vkey) {
    if (!results) {
        return false;
    }
    int n = len(win->findMatches);
    if (n == 0) {
        return false;
    }
    constexpr int kPage = 10;
    int cur = results->GetCurrentSelection();
    if (cur < 0) {
        cur = FindCurrentMatchIndex(win); // start from where the document already is
    }
    int idx;
    switch (vkey) {
        case VK_DOWN:
            // wrap like the compact bar's Find Next (issue #5692)
            idx = (cur < 0) ? 0 : (cur + 1) % n;
            break;
        case VK_UP:
            idx = (cur < 0) ? n - 1 : (cur - 1 + n) % n;
            break;
        case VK_HOME:
            idx = 0;
            break;
        case VK_END:
            idx = n - 1;
            break;
        case VK_NEXT: // Page Down
            // unlike the arrow keys, paging doesn't wrap around; it clamps to the
            // last match (issue #5742)
            if (cur < 0) {
                idx = 0;
            } else {
                idx = cur + kPage;
                if (idx >= n) {
                    idx = n - 1;
                }
            }
            break;
        case VK_PRIOR: // Page Up
            // clamp to the first match instead of wrapping (issue #5742)
            if (cur < 0) {
                idx = n - 1;
            } else {
                idx = cur - kPage;
                idx = std::max(idx, 0);
            }
            break;
        default:
            return false;
    }
    if (idx == cur) {
        return true; // e.g. a single match wrapping onto itself
    }
    results->SetCurrentSelection(idx);
    // ListBox_SetCurSel does not send LBN_SELCHANGE; navigate explicitly
    OnResultSelected();
    return true;
}

// Enter / F3 / the Next/Prev buttons: walk the results list when it is for the
// current term. If the find box changed (paste, WM_SETTEXT, debounce already
// fired), start a new search instead of stepping stale matches (issue #893).
void FindWindowWnd::FindNextOrPrev(bool forward) {
    if (FindFlushPendingSearch(win)) {
        return;
    }
    WPARAM dir = forward ? VK_DOWN : VK_UP;
    if (FindTermDiffersFromLast(win) || !MoveResultSelection(dir)) {
        forward ? FindNext(win) : FindPrev(win);
    }
}

void FindWindowWnd::SavePos() {
    if (docked || !HwndIsVisible(hwnd)) {
        return;
    }
    SaveFindWindowPos(win, HwndWindowRect(hwnd));
}

// re-apply theme colors after the user switches themes. The toolbar icons are
// baked into an image list at the current text color, so rebuild it; the
// controls and caption also need recoloring.
void FindWindowWnd::ApplyDarkMode() {
    DarkModeApplyToTitleBar(hwnd);
}

void FindWindowWnd::UpdateTheme() {
    WindowBase::UpdateTheme();
    pagesHint->SetColor(kColText, ThemeWindowTextDisabledColor());
    // the icons are drawn in the theme's text color, so re-render them
    UpdateButtonIcons();
}

void FindWindowWnd::OnTextChanged() {
    FindTextChanged(win, suppressTextChanged);
}

void FindWindowWnd::OnHistoryCommitted() {
    FindHistoryCommitted(win, edit, suppressTextChanged);
}

void FindWindowWnd::OnSize(WindowBase::SizeEvent* ev) {
    if (ev->msg == WM_SIZE) {
        RedrawAfterLayout();
        if (ev->type == SIZE_RESTORED) {
            // Restoring an owned floating window can expose the document
            // without causing the canvas to repaint. Find-match highlights
            // are canvas overlays, so redraw them explicitly (#6065).
            ScheduleRepaint(win, 0);
        }
        return;
    }
    if (ev->msg == WM_EXITSIZEMOVE) {
        HwndInvalidate(hwnd, true);
        SavePos();
    }
}

void FindWindowWnd::OnDpiChanged(WindowBase::DpiChangedEvent* ev) {
    // Don't apply the suggested rect until Create() finished: it would pin the
    // still-hidden popup to the primary monitor (#5998).
    HandleDpiChanged(this, ev);
}

void FindWindowWnd::OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev) {
    auto* mmi = ev->mmi;
    if (layout) {
        int clientMinDx = layout->MinIntrinsicWidth(0);
        int clientMinDy = layout->MinIntrinsicHeight(clientMinDx);
        Rect wr = HwndWindowRect(hwnd);
        Rect cr = HwndClientRect(hwnd);
        mmi->ptMinTrackSize.x = clientMinDx + (wr.dx - cr.dx);
        mmi->ptMinTrackSize.y = clientMinDy + (wr.dy - cr.dy);
        return;
    }
    int pad = DpiScale(kFindWinPadding);
    mmi->ptMinTrackSize.x = (2 * pad) + DpiScale(160);
    mmi->ptMinTrackSize.y = (2 * pad) + DpiScale(80);
}

void FindWindowWnd::OnClose(WindowBase::CloseEvent* /*ev*/) {
    // the caption close button hides the bar instead of destroying it
    HideFindWindow(win);
    // WmEvent.didHandle defaults true -> skip WindowBase::Destroy()
}

void FindWindowWnd::OnKeyDown(KeyEvent* ev) {
    HWND editHwnd = CbEditHwnd(edit);
    bool editFocused = edit && (ev->hwnd == edit->hwnd || ev->hwnd == editHwnd);
    bool historyDropped = editFocused && CbIsDropped(edit);
    switch (ev->vkey) {
        case 'F':
            if (ev->isCtrl && !ev->isAlt) {
                FocusFindEditSelectAll(win);
                ev->didHandle = true;
            }
            break;
        case VK_ESCAPE:
            // Give an open history dropdown the first Escape so it closes
            // without also hiding the Find window.
            if (historyDropped) {
                break;
            }
            HideFindWindow(win);
            ev->didHandle = true;
            break;
        case VK_RETURN: {
            // The combo owns Enter while its history is open (accepting the
            // highlighted entry also closes the dropdown).
            if (historyDropped) {
                break;
            }
            FindNextOrPrev(!ev->isShift);
            ev->didHandle = true;
            break;
        }
        case VK_F3: {
            // only when it is bound to them: Shortcuts can bind it to another
            // command, which its accelerator runs (#6722)
            int cmd = SafeAcceleratorCmd(VK_F3, ev->isCtrl, ev->isShift, ev->isAlt, false, GetMarkupSelection(win));
            if (cmd != CmdFindNext && cmd != CmdFindPrev) {
                break;
            }
            FindNextOrPrev(cmd == CmdFindNext);
            ev->didHandle = true;
            break;
        }
        case VK_DOWN:
        case VK_UP:
        case VK_NEXT:
        case VK_PRIOR:
            // Only borrow navigation keys from the search edit. The page-range
            // edit, results list, and open history dropdown handle their own.
            if (!editFocused || historyDropped || ev->isCtrl || ev->isAlt) {
                break;
            }
            ev->didHandle = MoveResultSelection(ev->vkey);
            break;
        case VK_HOME:
        case VK_END: {
            // Home/End in the page-range edit or results list remain native.
            if (!editFocused || ev->isAlt) {
                break;
            }
            // Ctrl+Home / Ctrl+End: always jump to first/last result (#5797)
            if (ev->isCtrl) {
                ev->didHandle = MoveResultSelection(ev->vkey);
                break;
            }
            // Home / End: if the caret is already at the start/end of the search
            // text, move the results list; otherwise let the combo move
            // the caret (same idea as the two-press pattern in the request).
            // Focus is on the combo's child edit, not the combo HWND.
            int selStart = 0, selEnd = 0;
            CbEditGetSelection(edit, selStart, selEnd);
            int textLen = CbGetTextLen(edit);
            bool toEnd = (ev->vkey == VK_END);
            bool caretAtBound = (selStart == selEnd) && (toEnd ? selEnd == textLen : selStart == 0);
            if (caretAtBound) {
                ev->didHandle = MoveResultSelection(ev->vkey);
            }
            // else leave didHandle false: Edit moves the caret
            break;
        }
    }
}

static void FloatDockedFindWindow(MainWindow* win) {
    if (IsMainWindowValidAndNotClosing(win) && IsFindWindowVisible(win) && FindInSidebar(win)) {
        SetFindWindowDocked(win, false);
    }
}

void FindWindowWnd::OnCommand(WindowBase::CommandEvent* ev) {
    int cmd = LOWORD(ev->wparam);
    switch (cmd) {
        case CmdFindPrev:
            FindNextOrPrev(false);
            break;
        case CmdFindNext:
            FindNextOrPrev(true);
            break;
        case CmdFindToggleMatchCase:
            FindToggleMatchCase(win);
            break;
        case CmdFindToggleMatchWholeWord:
            FindToggleMatchWholeWord(win);
            break;
        case CmdFindToggleWildcards:
            FindToggleWildcards(win);
            break;
        case kFindWinCloseCmdId:
            HideFindWindow(win);
            break;
        case CmdFindSidebar:
            // Docking destroys this window. Finish dispatching the click first.
            HwndPostCommand(win->hwndFrame, cmd);
            break;
        case kFindBarPinCmdId:
            // Undocking also recreates the window.
            uitask::Post(MkFunc0<MainWindow>(FloatDockedFindWindow, win), "FloatDockedFindWindow");
            break;
        case kFindWinPinCmdId:
            ToggleFloatingFindUI(win); // dock back to the compact toolbar bar
            break;
        default:
            return;
    }
    ev->didHandle = true;
}

//--- public API

// The floating, movable/resizable find UI (see SearchUI).
FindWindowWnd* CreateFindWindow(MainWindow* win) {
    auto* w = new FindWindowWnd();
    w->onCommand = MkMethod1<FindWindowWnd, WindowBase::CommandEvent*, &FindWindowWnd::OnCommand>(w);
    w->onSize = MkMethod1<FindWindowWnd, WindowBase::SizeEvent*, &FindWindowWnd::OnSize>(w);
    w->onDpiChanged = MkMethod1<FindWindowWnd, WindowBase::DpiChangedEvent*, &FindWindowWnd::OnDpiChanged>(w);
    w->onGetMinMaxInfo = MkMethod1<FindWindowWnd, WindowBase::GetMinMaxInfoEvent*, &FindWindowWnd::OnGetMinMaxInfo>(w);
    w->onClose = MkMethod1<FindWindowWnd, WindowBase::CloseEvent*, &FindWindowWnd::OnClose>(w);
    w->onKeyDown = MkMethod1<FindWindowWnd, KeyEvent*, &FindWindowWnd::OnKeyDown>(w);
    if (!w->Create(win)) {
        delete w;
        return nullptr;
    }
    return w;
}

void DeleteFindWindow(MainWindow* win) {
    FindWindowWnd* w = win->findWindow;
    if (!w) {
        return;
    }
    // Null first so a nested WM_DPICHANGED during DestroyWindow cannot
    // delete the same window twice (mirrors DeleteFindBar).
    win->findWindow = nullptr;
    // only if this window is the active find UI; the compact bar's edit must
    // survive us (mirrors DeleteFindBar)
    if (win->findEdit == w->edit) {
        win->findEdit = nullptr;
    }
    if (win->findPagesEdit == w->editPages) {
        win->findPagesEdit = nullptr;
    }
    if (w->hwnd) {
        ShowWindow(w->hwnd, SW_HIDE);
    }
    delete w;
}

static void PositionFindWindow(FindWindowWnd* w) {
    Rect r = FindWindowPlacementRect(w->win);
    SetWindowPos(w->hwnd, HWND_TOP, r.x, r.y, r.dx, r.dy, SWP_NOACTIVATE);
}

void SetTabFindWindowInputs(MainWindow* win, Str text, Str pages) {
    if (auto* w = win->findWindow) {
        w->suppressTextChanged = true;
        w->edit->SetText(text);
        w->editPages->SetText(pages);
        w->suppressTextChanged = false;
        w->savedSelPage = -1;
    }
}

HWND FindSidebarHwnd(MainWindow* win) {
    auto* w = win->findWindow;
    return w && w->docked ? w->hwnd : nullptr;
}

void ShowFindWindow(MainWindow* win, bool focus) {
    // hiding the bar aborts a running search or count (e.g. -search); restart below
    bool wasFinding = win->findThread != nullptr;
    bool wasCounting = win->findCountThread != nullptr;
    if (IsFindBarVisible(win)) {
        HideFindBar(win);
    }
    // Capture before we re-point findEdit at this window's (possibly empty) edit.
    // CLI -search writes the term into the hidden compact bar; without this the
    // floating window opens with a blank box and empty result rows (#6055).
    TempStr term = CurrentFindTermTemp(win);
    // Recreate only when crossing between an owned popup and a frame child.
    bool rehost = win->findWindow && win->findWindow->docked != FindInSidebar(win);
    TempStr pages{};
    if (rehost) {
        pages = win->findWindow->editPages->GetTextTemp();
        DeleteFindWindow(win);
    }
    if (!win->findWindow) {
        win->findWindow = CreateFindWindow(win);
    }
    if (!win->findWindow) {
        return;
    }
    FindWindowWnd* w = win->findWindow;
    win->findEdit = w->edit; // make this the active find edit
    win->findPagesEdit = w->editPages;
    if (rehost) {
        SetTabFindWindowInputs(win, term, pages);
    }
    if (len(term) > 0 && CbGetTextLen(win->findEdit) == 0) {
        w->suppressTextChanged = true;
        win->findEdit->SetText(term);
        w->suppressTextChanged = false;
    }
    FindWindowSetMatchCaseChecked(win, win->findMatchCase);
    FindWindowSetMatchWholeWordChecked(win, win->findMatchWholeWord);
    FindWindowSetWildcardsChecked(win, win->findWildcards);
    if (!w->docked) {
        PositionFindWindow(w);
    }
    // Hidden-window DPI queries keep the caller's scale; use the monitor we
    // actually placed the window on (issue #5998).
    Rect wr = HwndWindowRect(w->hwnd);
    w->UpdateDpi(DpiGetForPoint(wr.x + (wr.dx / 2), wr.y + (wr.dy / 2)));
    w->Layout();
    ShowWindow(w->hwnd, focus ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (w->docked) {
        ScheduleUiUpdate(win, kUiForceRelayout);
    }
    if (focus) {
        win->findEdit->SetFocus();
        CbEditSelectAll(win->findEdit);
    }
    if (!focus) {
        // Restoring a tab: its cached rows and selection are installed next.
        return;
    }
    // populate the results list: show what's cached, and (re)run the search for
    // the current term so snippets get built now that the window is visible
    w->RefreshResults();
    if (wasFinding && !win->findThread && len(term) > 0) {
        FindTextOnThread(win, TextSearch::Direction::Forward, term, true, true);
    }
    if (wasCounting && !win->findCountThread) {
        EnsureFindSnippets(win);
    }
    // a CLI/DDE search still running fills the list itself: FindEndTask ->
    // UpdateMatchCount requests snippets now that the window is visible
    if (CbGetTextLen(win->findEdit) == 0 || win->findThread) {
        return;
    }
    // finish off a completed search's rows (the compact bar built no snippets,
    // and hiding it dropped the rows), but don't start a new search: a term
    // merely restored into the box is a starting point, not a request
    bool finished = len(win->findMatches) > 0 || HasFindCountFor(win, win->findEdit->GetTextTemp());
    if (finished && !win->findCountHasSnippets) {
        EnsureFindSnippets(win);
    }
}

void HideFindWindow(MainWindow* win, bool switchingTab) {
    if (!win->findWindow) {
        return;
    }
    win->findWindow->SavePos();
    // Cancel any deferred GoToFindMatch so it cannot run after the document/tab
    // that owned these matches is gone (issue #5807).
    AtomicIntInc(&win->findWindow->pendingNavEpoch);
    ClearFindMatches(win);
    // drop the active TextSearch hit so closing find clears the highlight;
    // F3 still works (FindNext re-searches) and paints the new hit (#5802)
    if (DisplayModel* dm = win->AsFixed(); dm && !switchingTab) {
        if (dm->textSearch) {
            dm->textSearch->Reset();
        }
    }
    AbortFinding(win, true);
    ShowWindow(win->findWindow->hwnd, SW_HIDE);
    if (win->findWindow->docked) {
        ScheduleUiUpdate(win, kUiForceRelayout);
    }
    HwndSetFocus(win->hwndFrame);
    ScheduleRepaint(win, 0);
}

bool IsFindWindowVisible(MainWindow* win) {
    return win->findWindow && HwndIsVisible(win->findWindow->hwnd);
}

Str FindWindowStatus(MainWindow* win) {
    auto* w = win->findWindow;
    return w && w->status ? w->status->s : Str{};
}

void FindWindowSetStatus(MainWindow* win, Str s, int totalHits) {
    if (win->findWindow && win->findWindow->status) {
        FindWindowWnd* w = win->findWindow;
        Str text = s ? s : StrL("");
        bool capped = str::EndsWith(text, StrL("+"));
        bool widthChanged = w->UpdateStatusWidth(totalHits, capped);
        w->status->SetText(text);
        if (IsFindWindowVisible(win)) {
            if (widthChanged) {
                w->Layout();
            } else {
                w->status->Invalidate();
            }
        }
    }
}

// idx into FindWindowWnd::btns
constexpr int kBtnMatchCase = 2;
constexpr int kBtnMatchWholeWord = 3;
constexpr int kBtnWildcards = 4;
static_assert(kFindWinBtnCmds[kBtnMatchCase] == CmdFindToggleMatchCase);
static_assert(kFindWinBtnCmds[kBtnMatchWholeWord] == CmdFindToggleMatchWholeWord);

static void FindWindowSetBtnChecked(MainWindow* win, int idx, bool checked) {
    if (!win->findWindow) {
        return;
    }
    VirtIconButton* b = win->findWindow->btns[idx];
    if (!b || b->isSelected == checked) {
        return;
    }
    b->isSelected = checked;
    b->Invalidate();
}

void FindWindowSetMatchCaseChecked(MainWindow* win, bool checked) {
    FindWindowSetBtnChecked(win, kBtnMatchCase, checked);
}

void FindWindowSetMatchWholeWordChecked(MainWindow* win, bool checked) {
    FindWindowSetBtnChecked(win, kBtnMatchWholeWord, checked);
}

void FindWindowSetWildcardsChecked(MainWindow* win, bool checked) {
    FindWindowSetBtnChecked(win, kBtnWildcards, checked);
}

bool FindWindowLanguageMatches(MainWindow* win) {
    auto* w = win->findWindow;
    if (!w) {
        return true;
    }
    WCHAR cue[256]{};
    SendMessageW(w->edit->hwnd, CB_GETCUEBANNER, (WPARAM)cue, dimof(cue));
    if (!str::Eq(ToUtf8Temp(cue), Tr("Find")) || !str::Eq(HwndGetTextTemp(w->hwnd), Tr("Find"))) {
        return false;
    }
    for (auto* b : w->btns) {
        if (!str::Eq(b->tooltip, FindWindowButtonTooltip(b->id))) {
            return false;
        }
    }
    return str::Eq(w->pagesLabel->s, Tr("Pages")) && str::Eq(w->pagesHint->s, PageRangeHintTemp());
}

void FindWindowLanguageChanged(MainWindow* win) {
    auto* w = win->findWindow;
    if (!w) {
        return;
    }
    CbSetCueBanner(w->edit, Tr("Find"));
    for (auto* b : w->btns) {
        b->SetTooltip(FindWindowButtonTooltip(b->id));
    }
    HwndSetText(w->hwnd, Tr("Find"));
    w->pagesLabel->SetText(Tr("Pages"));
    w->pagesHint->SetText(PageRangeHintTemp());
    if (WindowSetRtl(w, IsUIRtl())) {
        HwndSetRtl(w->editPages->hwnd, false);
        HwndSetWindowStyle(w->editPages->hwnd, ES_RIGHT, IsUIRtl());
    }
    if (IsFindWindowVisible(win)) {
        w->Layout();
    }
}

// repopulate the results list from win->findMatches (no-op if not visible).
// allowNavigation=false for streamed partial updates: don't navigate the
// document (navigation would cancel the in-flight count scan)
void FindWindowRefreshResults(MainWindow* win, bool allowNavigation) {
    if (IsFindWindowVisible(win)) {
        win->findWindow->RefreshResults(allowNavigation);
    }
}

// remember the selected result by match identity (page + glyph) so the next
// FindWindowRefreshResults can restore it even though the list was re-sorted
// or grew at the front. Call before changing win->findMatches
void FindWindowSaveSelectedMatch(MainWindow* win) {
    if (IsFindWindowVisible(win)) {
        win->findWindow->SaveSelectedMatch();
    }
}

// re-apply theme colors/icons to the floating window after a theme change
void UpdateFindWindowTheme(MainWindow* win) {
    if (win->findWindow) {
        win->findWindow->UpdateTheme();
    }
}

int FindWindowFontHeight(MainWindow* win) {
    if (!win || !win->findWindow || !win->findWindow->edit) {
        return 0;
    }
    return PlatformFontLineHeight(win->findWindow->edit->GetFont());
}

void FindWindowSyncHistory(MainWindow* win) {
    if (win && win->findWindow && win->findWindow->edit) {
        ApplyFindHistory(win, win->findWindow->edit);
    }
}

// term the pending / finished FindResultsOrderResultTemp scan was started for
static Str gFindOrderTerm;

// Report the order of the floating results list, to verify results are always
// listed in document order. The count scan starts at the page that is current
// when it begins and wraps around, so it finds matches out of order (e.g. 89,
// 104, 47 when starting on page 89) -- they get re-sorted before being
// installed. The scan is async, so the first call starts it and every call
// reports NOTREADY until it finishes; the test polls.
// Test hook: run a search from startPage and report the results list order.
TempStr FindResultsOrderResultTemp(Str term, int startPage, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (str::IsEmptyOrWhiteSpace(term)) {
        return fail(StrL("ERROR missing term"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->AsFixed()) {
        return fail(StrL("NOTREADY no-doc"));
    }
    if (!str::Eq(gFindOrderTerm, term)) {
        str::ReplaceWithCopy(&gFindOrderTerm, term);
        // start the search the way find-as-you-type does, from `startPage`
        if (startPage > 0) {
            win->ctrl->GoToPage(startPage, false);
        }
        ShowFindWindow(win);
        if (win->findEdit) {
            win->findEdit->SetText(term);
        }
        OnFindBarTextChanged(win);
        FindFlushPendingSearch(win); // run it now instead of waiting out the debounce
        return fail(StrL("NOTREADY scan-started"));
    }
    if (!win->findCountValid) {
        return fail(StrL("NOTREADY scanning"));
    }
    FindWindowWnd* fw = win->findWindow;
    if (!fw || !fw->results) {
        return fail(StrL("ERROR no-find-window"));
    }

    int n = len(win->findMatches);
    for (int i = 0; i < n; i++) {
        if (str::ContainsChar(win->findMatches[i].snippet, '\0')) {
            return fail(fmt("ERROR embedded-nul snippet=%d", i));
        }
    }
    out.Append(fmt("OK n=%d sel=%d pages=", n, fw->results->GetCurrentSelection()));
    for (int i = 0; i < n; i++) {
        if (i > 0) {
            out.AppendChar(',');
        }
        out.Append(fmt("%d", win->findMatches[i].startPage));
    }
    if (fw->btns[0] && fw->btns[1]) {
        Rect prev = fw->btns[0]->lastBounds;
        Rect next = fw->btns[1]->lastBounds;
        out.Append(fmt(" prev=%d,%d,%d,%d next=%d,%d,%d,%d", prev.x, prev.y, prev.dx, prev.dy, next.x, next.y, next.dx,
                       next.dy));
    }
    out.AppendChar('\n');
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// Headless draw test for issue #5736: match highlights must not bleed into the page column.
// Report the floating Find window's term and whether result snippets are filled
// (CLI -search then Ctrl+F used to open an empty box / empty rows, #6055).
TempStr FindWindowContentsResultTemp(int* exitCodeOut) {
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
    if (!win || !win->AsFixed()) {
        return fail(StrL("NOTREADY no-doc"));
    }

    ShowFindWindow(win);

    TempStr term = win->findEdit ? win->findEdit->GetTextTemp() : TempStr{};
    // a [Search] or -search fills the box only once its search got going
    if (len(term) == 0) {
        return fail(StrL("NOTREADY empty-term"));
    }
    if (win->findThread || win->findCountThread || !win->findCountValid || !win->findCountHasSnippets) {
        return fail(StrL("NOTREADY snippets"));
    }

    int n = len(win->findMatches);
    int nSnippets = 0;
    for (int i = 0; i < n; i++) {
        if (len(win->findMatches[i].snippet) > 0) {
            nSnippets++;
        }
    }
    if (n == 0) {
        return fail(StrL("ERROR no-matches"));
    }
    if (nSnippets == 0) {
        return fail(StrL("ERROR empty-snippets"));
    }

    out.Append(fmt("OK term=%s n=%d snippets=%d first=%s\n", term, n, nSnippets, win->findMatches[0].snippet));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

TempStr FindResultPageColumnClipResultTemp(int* exitCodeOut) {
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
    if (!win || !win->ctrl) {
        return fail(StrL("NOTREADY no-doc"));
    }
    if (!win->findWindow) {
        win->findWindow = CreateFindWindow(win);
    }
    FindWindowWnd* fw = win->findWindow;
    if (!fw || !fw->results) {
        return fail(StrL("ERROR no-find-window"));
    }

    ClearFindMatches(win);
    FindMatch fm;
    fm.startPage = 1;
    str::ReplaceWithCopy(&fm.snippet, StrL("longprefix testword suffix"));
    VecAppend(win->findMatches, fm);
    fw->filterWords.Reset();
    fw->filterWords.Append(StrL("testword"));

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) {
        return fail(StrL("ERROR no-screen-dc"));
    }
    const int w = 110;
    const int h = DpiScale(20);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmp = CreateCompatibleBitmap(hdcScreen, w, h);
    if (!hdcMem || !hbmp) {
        if (hdcMem) {
            DeleteDC(hdcMem);
        }
        if (hbmp) {
            DeleteObject(hbmp);
        }
        ReleaseDC(nullptr, hdcScreen);
        return fail(StrL("ERROR no-mem-dc"));
    }
    HGDIOBJ oldBmp = SelectObject(hdcMem, hbmp);

    // scoped: GfxDirect2D reaches the bitmap only when destroyed, and the
    // GetPixel() probe below needs the pixels to be there
    {
        Gfx* gfx = GfxCreate(hdcMem);
        VirtListBox::DrawItemEvent ev;
        ev.listBox = fw->results;
        ev.gfx = gfx;
        ev.itemRect = {0, 0, w, h};
        ev.itemIndex = 0;
        ev.selected = false;
        fw->DrawResultItem(&ev);
        delete gfx;
    }

    Color px = GetPixel(hdcMem, w - 3, h / 2);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hbmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
    ClearFindMatches(win);

    bool isYellow = GetRValue(px) > 200 && GetGValue(px) > 200 && GetBValue(px) < 100;
    if (isYellow) {
        out.Append(fmt("FAIL pixel=0x%06x\n", (unsigned)px));
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    }
    out.Append(fmt("OK pixel=0x%06x\n", (unsigned)px));
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}
