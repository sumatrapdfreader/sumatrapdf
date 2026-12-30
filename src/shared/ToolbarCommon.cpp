/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "Accelerators.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayMode.h"
#include "DisplayModel.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Selection.h"
#include "AnnotPlacement.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Tabs.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "Menu.h"
#include "SearchAndDDE.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "PagePosition.h"
#include "FindBar.h"
#include "SumatraDialogs.h"
#include "Translations.h"
#include "SvgIcons.h"
#include "Theme.h"
#include "ReadAloud.h"
#include "Toolbar.h"
#include "ToolbarCommon.h"

int gLayoutButtonsCount = 0;

// 128 should be more than enough
// we use static array so that we don't have to generate
// code for Vec<ToolbarButtonInfo>

// +1 to ensure there's always space for WarningsMsgId button
ToolbarButtonInfo gCustomButtons[kMaxCustomButtons + 1];

static int gCustomButtonsCount = 0;

ToolbarPageText GetToolbarPageText(DocController* ctrl, int pageCount) {
    ToolbarPageText text{};
    if (pageCount <= 0) {
        text.suffix = StrL(" ");
        return text;
    }
    if (ShowChapterUi(ctrl)) {
        text.suffix = fmt(" / %d", ctrl->ChapterPageCount(ctrl->CurrentLocation().chapter));
        return text;
    }
    if (!ctrl || !ctrl->HasPageLabels()) {
        text.suffix = fmt(" / %d", pageCount);
        return text;
    }

    DisplayModel* dm = ctrl->AsFixed();
    int logicalCount = dm ? dm->LogicalPageCount() : pageCount;
    bool showLogicalCount = logicalCount > 0 && logicalCount != pageCount;
    if (showLogicalCount) {
        text.prefix = fmt(" / %d (", logicalCount);
    }
    text.number = fmt("%d", ctrl->CurrentPageNo());
    text.suffix = showLogicalCount ? fmt(" / %d)", pageCount) : fmt(" / %d", pageCount);
    text.digits = len(fmt("%d", pageCount));
    return text;
}

// Light theme ControlBackgroundColor is white, which is what the old themed
// rebar/toolbar painted. Other themes use their control background.
Color TbBgColor() {
    return ThemeControlBackgroundColor();
}

Color TbTextColor() {
    if (IsCurrentThemeDefault() && !ThemeColorizeControls()) {
        return SysControlTextColor();
    }
    return ThemeWindowTextColor();
}

Color TbDisabledColor() {
    if (IsCurrentThemeDefault() && !ThemeColorizeControls()) {
        return SysDisabledTextColor();
    }
    return ThemeWindowTextDisabledColor();
}

Color TbHoverColor() {
    return ThemeHotBackgroundColor();
}

// A ground a shade off the normal one, for telling two areas of a drop-down
// apart. Well short of the hover highlight, which is 20 units off: this is a
// cue, not something lit up.
Color TbSubtleBgColor() {
    return AccentColor(TbBgColor(), 8);
}

Color TbSelectedColor() {
    return AccentColor(TbBgColor(), 28);
}

Color TbEdgeColor() {
    return ThemeEdgeColor();
}

// Old Win32 toolbar: TBMETRICS.cyPad defaults to 6, then we added DpiScale(2).
// TB_SETBUTTONSIZE cannot go below image + 2*cyPad, so that was the bar height.
int ToolbarCyPad() {
    return 6 + DpiScale(2);
}

int ToolbarRowDy(int iconSize) {
    return iconSize + (2 * ToolbarCyPad());
}

bool HasToolbarButtonContent(const ToolbarButtonInfo& tbi) {
    return tbi.icon || tbi.isText || !str::IsEmptyOrWhiteSpace(tbi.svgIcon);
}

int TotalButtonsCount() {
    return gLayoutButtonsCount + gCustomButtonsCount;
}

int OriginalCommandId(int cmdId) {
    CustomCommand* cmd = FindCustomCommand(cmdId);
    return cmd ? cmd->origId : cmdId;
}

TempStr ToolbarTipTemp(int cmdId, Str tip, bool translate) {
    TempStr s = translate ? trans::GetTranslation(tip) : TempStr(tip);
    // some tips are menu strings: "Rotate &Left" shows as "Rotate Left" (#6469)
    s = ParseMenuAccelTextTemp(s).display;
    TempStr accelStr = AppendAccelKeyToMenuStringTemp({}, cmdId);
    if (accelStr) {
        Str accel = accelStr.len > 1 ? Str(accelStr.s + 1, accelStr.len - 1) : accelStr;
        s = str::JoinTemp(s, fmt(" (%s)", accel));
    }
    return s;
}

// toolbar mode for this window: Fullscreen.Toolbar in fullscreen, else Toolbar
int ToolbarModeForWindow(MainWindow* win) {
    if (win->IsFullScreen()) {
        return FullscreenToolbarModeFromPrefs();
    }
    return ToolbarModeFromPrefs();
}

static TempStr ShortcutToolbarToolTipTemp(Shortcut* shortcut) {
    if (!str::IsEmptyOrWhiteSpace(shortcut->name)) {
        return shortcut->name;
    }
    CustomCommand* cmd = FindCustomCommand(shortcut->cmdId);
    if (cmd && cmd->name) {
        return cmd->name;
    }
    int origId = cmd ? cmd->origId : shortcut->cmdId;
    if (origId > 0 && origId < CmdLast) {
        Str desc = GetCommandDescription(origId);
        if (desc) {
            return desc;
        }
    }
    return shortcut->cmd;
}

static TempStr CustomCommandToolbarToolTipTemp(CustomCommand* cmd, Str fallback) {
    if (cmd && !str::IsEmptyOrWhiteSpace(cmd->name)) {
        return cmd->name;
    }
    if (!str::IsEmptyOrWhiteSpace(fallback)) {
        return fallback;
    }
    return Tr("External Viewer");
}

// the strings are copies: a settings reload frees the shortcuts and custom
// commands they come from, while hover and dumps read them until the next rebuild
static void AddCustomButton(int cmdId, Str svgIcon, Str toolTip, bool isText) {
    ToolbarButtonInfo& tbi = gCustomButtons[gCustomButtonsCount++];
    tbi = ToolbarButtonInfo{};
    tbi.cmdId = cmdId;
    tbi.svgIcon = str::Dup(svgIcon);
    tbi.toolTip = str::Dup(toolTip);
    tbi.isText = isText;
}

static void FreeCustomButtons() {
    for (int i = 0; i < gCustomButtonsCount; i++) {
        str::FreePtr(&gCustomButtons[i].svgIcon);
        str::FreePtr(&gCustomButtons[i].toolTip);
    }
    gCustomButtonsCount = 0;
}

void PopulateCustomToolbarButtons() {
    FreeCustomButtons();
    for (Shortcut* shortcut : *gSettings->shortcuts) {
        if (gCustomButtonsCount >= kMaxCustomButtons) {
            break;
        }
        if (!str::IsEmptyOrWhiteSpace(shortcut->toolbarSvgIcon)) {
            AddCustomButton(shortcut->cmdId, shortcut->toolbarSvgIcon, ShortcutToolbarToolTipTemp(shortcut), false);
            continue;
        }
        if (!str::IsEmptyOrWhiteSpace(shortcut->toolbarText)) {
            AddCustomButton(shortcut->cmdId, {}, shortcut->toolbarText, true);
        }
    }

    // add toolbar buttons from custom commands with toolbar settings (e.g. ExternalViewers).
    // gFirstCustomCommand is a prepend-only list, so walking it directly yields
    // the commands in reverse creation order and the buttons would show up in
    // the reverse of the order the user listed them in (#5869)
    Vec<CustomCommand*> customCmds;
    for (auto* cc = gFirstCustomCommand; cc; cc = cc->next) {
        VecAppend(customCmds, cc);
    }
    VecReverse(customCmds);
    for (CustomCommand* cc : customCmds) {
        if (gCustomButtonsCount >= kMaxCustomButtons) {
            break;
        }
        Str svgIcon = GetCommandStringArg(cc, kCmdArgToolbarSvgIcon, {});
        Str tbText = GetCommandStringArg(cc, kCmdArgToolbarText, {});
        if (!str::IsEmptyOrWhiteSpace(svgIcon)) {
            AddCustomButton(cc->id, svgIcon, CustomCommandToolbarToolTipTemp(cc, tbText), false);
            continue;
        }
        if (str::IsEmptyOrWhiteSpace(tbText)) {
            continue;
        }
        AddCustomButton(cc->id, {}, tbText, true);
    }
}

int ToolbarIconSize() {
    return RoundUp(DpiScale(gSettings->toolbarSize), 4);
}

// The widest row of the pyramid: the smallest w with 1+2+...+w >= n, so the
// rows w, w-1, ... w-k hold every item with only the last one part-full. 26
// items give 7, 6, 5, 4, 3 and a last row of 1.
int HoverPyramidTopRow(int n) {
    int w = 1;
    while (((w * (w + 1)) / 2) < n) {
        w++;
    }
    return w;
}

bool IsConfigureViewButton(int cmdId) {
    return cmdId == CmdZoomFitWidthAndContinuous || cmdId == CmdZoomFitPageAndSinglePage;
}

// What the zoom strip lists: the levels the zoom buttons step through, so a
// click on one of them is the same jump the buttons make in one go, plus the
// two fit modes where 100% is. GetDefaultZoomLevels() is ZoomLevels from the
// settings when it is set, otherwise the built-in list, and GetZoomStepCmdIds()
// has a command for each of them, in the same order.
void ZoomHoverLevels(Vec<ZoomHoverLevel>& out) {
    int n = 0;
    float* levels = GetDefaultZoomLevels(&n);
    Vec<int>* cmdIds = GetZoomStepCmdIds();
    if (!levels || !cmdIds || len(*cmdIds) != n) {
        return;
    }
    bool addedFits = false;
    for (int i = 0; i < n; i++) {
        if (!addedFits && levels[i] > 100) {
            // the fit modes go where their size puts them, i.e. right after
            // 100% in every list that has it
            VecAppend(out, ZoomHoverLevel{kZoomFitPage, CmdZoomFitPage});
            VecAppend(out, ZoomHoverLevel{kZoomFitWidth, CmdZoomFitWidth});
            addedFits = true;
        }
        VecAppend(out, ZoomHoverLevel{levels[i], (*cmdIds)[i]});
    }
    if (!addedFits) {
        VecAppend(out, ZoomHoverLevel{kZoomFitPage, CmdZoomFitPage});
        VecAppend(out, ZoomHoverLevel{kZoomFitWidth, CmdZoomFitWidth});
    }
}

// the zoom the toolbar shows between Zoom Out and Zoom In, e.g. "125%"; the
// actual zoom in a fit mode. Empty without a document
TempStr ToolbarZoomTextTemp(MainWindow* win) {
    DocController* ctrl = win && !win->IsCurrentTabAbout() ? win->ctrl : nullptr;
    float zoom = ctrl ? ctrl->GetZoomVirtual(true) : 0;
    if (zoom <= 0) {
        return str::DupTemp(StrL(""));
    }
    return fmt("%d%%", (int)(zoom + 0.5f));
}

// which of the levels the document is at, exact match only, -1 when it is at
// none of them (a zoom typed into Custom Zoom, or a fit mode not listed)
int ZoomHoverCurrentIdx(MainWindow* win, const Vec<ZoomHoverLevel>& levels) {
    DocController* ctrl = win ? win->ctrl : nullptr;
    if (!ctrl) {
        return -1;
    }
    float current = ctrl->GetZoomVirtual(false);
    // the same fuzz DisplayModel::GetNextZoomStep uses to match a level
    constexpr float kZoomFuzz = 0.01f;
    for (int i = 0; i < len(levels); i++) {
        float zl = levels[i].zoom;
        if (current + kZoomFuzz >= zl && current - kZoomFuzz <= zl) {
            return i;
        }
    }
    return -1;
}

ParsedColor* AnnotPresetColorSetting(int cmdId) {
    if (!gSettings) {
        return nullptr;
    }
    Annotations& a = gSettings->annotations;
    switch (cmdId) {
        // the highlighter makes highlight annotations
        case CmdAnnotationHighlightBrush:
        case CmdCreateAnnotHighlight:
            return &a.highlightColor;
        case CmdCreateAnnotUnderline:
            return &a.underlineColor;
        case CmdCreateAnnotSquiggly:
            return &a.squigglyColor;
        case CmdCreateAnnotStrikeOut:
            return &a.strikeOutColor;
        case CmdCreateAnnotText:
            return &a.textIconColor;
        case CmdCreateAnnotFreeText:
            // the text's color; the box behind it is FreeTextBackgroundColor
            return &a.freeTextColor;
        case CmdCreateAnnotLine:
            return &a.lineColor;
        case CmdCreateAnnotPolyLine:
            return &a.polyLineColor;
        case CmdCreateAnnotSquare:
            return &a.squareColor;
        case CmdCreateAnnotCircle:
            return &a.circleColor;
        case CmdCreateAnnotPolygon:
            return &a.polygonColor;
        case CmdInkHighlighter:
        case CmdCreateAnnotInk:
            return &a.inkColor;
        case CmdCreateAnnotStamp:
            return &a.stampColor;
        case CmdCreateAnnotCaret:
            return &a.caretColor;
        case CmdCreateAnnotFileAttachment:
            return &a.fileAttachmentColor;
    }
    return nullptr;
}

// What an annotation is made in when its setting is empty: MuPDF's defaults,
// which are also what Acrobat, PDF-XChange and Foxit use
static Color AnnotDefaultColor(int cmdId) {
    switch (cmdId) {
        case CmdCreateAnnotText:
        case CmdCreateAnnotFileAttachment:
            return MkRgb(0xff, 0xff, 0);
        case CmdCreateAnnotFreeText:
            return MkRgb(0, 0, 0);
        case CmdCreateAnnotCaret:
            return MkRgb(0, 0, 0xff);
        case CmdCreateAnnotLine:
        case CmdCreateAnnotPolyLine:
        case CmdCreateAnnotSquare:
        case CmdCreateAnnotCircle:
        case CmdCreateAnnotPolygon:
        case CmdCreateAnnotStamp:
            return MkRgb(0xff, 0, 0);
        case CmdInkHighlighter:
        case CmdCreateAnnotInk:
            // 40% yellow, Annotations.InkColor's default
            return 0x6600ffff;
    }
    return kColorUnset;
}

// The colors a button offers. Ink has its own, translucent ones: they are
// exactly what it paints. cmdId 0 is not a button, and gets the presets
Str* AnnotPresetColorList(int cmdId) {
    if (!gSettings) {
        return nullptr;
    }
    Annotations& a = gSettings->annotations;
    return (cmdId == CmdCreateAnnotInk || cmdId == CmdInkHighlighter) ? &a.inkColors : &a.presetColors;
}

// the color the button's next annotation is made in
Color AnnotColorForCmd(int cmdId) {
    ParsedColor* setting = AnnotPresetColorSetting(cmdId);
    Color col = setting ? GetParsedColor(*setting, kColorUnset) : kColorUnset;
    return col != kColorUnset ? col : AnnotDefaultColor(cmdId);
}

void SetAnnotPresetColor(int cmdId, Color col) {
    ParsedColor* setting = AnnotPresetColorSetting(cmdId);
    if (!setting) {
        return;
    }
    SetColorText(*setting, SerializeColorTemp(col));
    ScheduleSaveSettings();
}

// whether the button's annotation can be made out of the text selected right now
bool CanCreateAnnotFromSelection(MainWindow* win, int cmdId) {
    switch (cmdId) {
        case CmdCreateAnnotHighlight:
        case CmdCreateAnnotUnderline:
        case CmdCreateAnnotSquiggly:
        case CmdCreateAnnotStrikeOut:
            break;
        default:
            return false;
    }
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !win->showSelection || !tab->selectionOnPage) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (dm && dm->textSelection && dm->textSelection->result.len > 0) {
        return true;
    }
    return cmdId == CmdCreateAnnotHighlight && IsDrawnRectSelection(win);
}

// alpha 0 and 0xff both mean opaque, so a palette color matches an
// annotation's even when only one of the two spells the alpha out
bool SameColorAndAlpha(Color a, Color b) {
    u8 aa = GetAlpha(a);
    u8 ab = GetAlpha(b);
    if (aa == 0) {
        aa = 0xff;
    }
    if (ab == 0) {
        ab = 0xff;
    }
    return ((a & 0xffffff) == (b & 0xffffff)) && (aa == ab);
}

static ToolbarButtonInfo gToolbarButtons[] = {
    {gIconFileOpen, CmdOpenFile, TrN("Open")},
    {gIconPrint, CmdPrint, TrN("Print")},
    {nullptr, 0, {}},          // separator
    {nullptr, PageInfoId, {}}, // text box for page number + show current page / no of pages
    {gIconPagePrev, CmdGoToPrevPage, TrN("Previous Page")},
    {gIconPageNext, CmdGoToNextPage, TrN("Next Page")},
    {nullptr, 0, {}}, // separator
    {gIconNavigateBack, CmdNavigateBack, TrN("Back")},
    {gIconNavigateForward, CmdNavigateForward, TrN("Forward")},
    {nullptr, 0, {}}, // separator
    {gIconOcr, CmdToggleAutoOcr, TrN("Auto OCR")},
    {nullptr, 0, {}}, // separator
    {gIconLayoutContinuous, CmdZoomFitWidthAndContinuous, TrN("Fit Width and Show Pages Continuously")},
    {gIconLayoutSinglePage, CmdZoomFitPageAndSinglePage, TrN("Fit a Single Page")},
    {gIconRotateLeft, CmdRotateLeft, TrN("Rotate &Left")},
    {gIconRotateRight, CmdRotateRight, TrN("Rotate &Right")},
    {gIconZoomOut, CmdZoomOut, TrN("Zoom Out")},
    // the current zoom as text, e.g. "125%"; a click opens Custom Zoom
    {nullptr, CmdZoomCustom, TrN("Custom Zoom"), {}, true},
    {gIconZoomIn, CmdZoomIn, TrN("Zoom In")},
    {nullptr, 0, {}}, // separator
    {gIconSearch, CmdFindFirst, TrN("Find")},
    {nullptr, 0, {}}, // separator
    {gIconEditAnnotations, CmdToggleEditPDF, TrN("Edit PDF")},
};

constexpr int kButtonsCount = dimof(gToolbarButtons);

// built-in buttons that are only on the toolbar when ToolbarCustomLayout lists them
static ToolbarButtonInfo gOptionalToolbarButtons[] = {
    {gIconSpeak, CmdToggleReadAloud, TrN("Read Aloud")},
    {gIconHomeThumbnails, CmdAllTools, TrN("All Tools")},
    {gIconMatchCase, CmdFindReplace, TrN("Find and Replace")},
    {gIconAnnotRedact, CmdFindRedact, TrN("Find and Redact")},
    {gIconListDetails, CmdReviewAnnotations, TrN("Review Annotations")},
    {gIconChapterPrev, CmdGoToPrevChapter, TrN("Previous Chapter")},
    {gIconChapterNext, CmdGoToNextChapter, TrN("Next Chapter")},
    {gIconTabPrev, CmdPrevTab, TrN("Previous Tab")},
    {gIconTabList, CmdNavigateTabs, TrN("Navigate Tabs")},
    {gIconTabOverview, CmdTabOverview, TrN("Open Tabs Overview")},
    {gIconTabNext, CmdNextTab, TrN("Next Tab")},
    {gIconSidebar, CmdToggleSidebar, TrN("Toggle Sidebar")},
    {gIconAIChat, CmdToggleAIChat, TrN("AI Chat")},
};

// The built-in buttons actually on the toolbar, which is gToolbarButtons unless
// ToolbarCustomLayout asks for a different set / order (issue #5095). A layout
// can repeat a button, so allow for more than the default count.

ToolbarButtonInfo gLayoutButtons[kMaxLayoutButtons];

static Str gLayoutParsedFrom;

bool gLayoutParsed = false;

static void SplitToolbarLayout(StrVec* names, Str setting) {
    // Commas and semicolons are also accepted as separators between names.
    TempStr normalized = str::ReplaceTemp(setting, StrL(","), StrL(" "));
    normalized = str::ReplaceTemp(normalized, StrL(";"), StrL(" "));
    Split(names, normalized, StrL(" "), true);
}

// Work out which built-in buttons the toolbar has, and in which order. Empty
// ToolbarCustomLayout (the default) means the standard layout; otherwise the
// setting lists the buttons the user wants: a command name puts that button
// there, `|` a separator, `PageInfo` the page number box, and leaving a button
// out is how you hide it (issue #5095).
void PopulateToolbarLayout() {
    Str setting = gSettings->toolbarCustomLayout;
    if (gLayoutParsed && str::Eq(setting, gLayoutParsedFrom)) {
        return;
    }
    str::Free(gLayoutParsedFrom);
    gLayoutParsedFrom = str::Dup(setting);
    gLayoutParsed = true;
    gLayoutButtonsCount = 0;

    auto addButton = [](const ToolbarButtonInfo& tbi) {
        if (gLayoutButtonsCount < kMaxLayoutButtons) {
            gLayoutButtons[gLayoutButtonsCount++] = tbi;
        }
    };
    auto useDefaultLayout = [&addButton]() {
        for (const ToolbarButtonInfo& tbi : gToolbarButtons) {
            addButton(tbi);
        }
    };

    if (str::IsEmptyOrWhiteSpace(setting)) {
        useDefaultLayout();
        return;
    }

    StrVec names;
    SplitToolbarLayout(&names, setting);
    for (Str name : names) {
        Str tok = name;
        str::TrimWSInPlace(tok, str::TrimOpt::Both);
        if (len(tok) == 0) {
            continue;
        }
        if (str::Eq(tok, StrL("|")) || str::EqI(tok, StrL("Separator"))) {
            addButton({nullptr, 0, {}});
            continue;
        }
        if (str::EqI(tok, StrL("PageInfo"))) {
            addButton({nullptr, PageInfoId, {}});
            continue;
        }
        int cmdId = GetCommandIdByName(tok);
        const ToolbarButtonInfo* found = nullptr;
        for (int i = 0; i < kButtonsCount && cmdId != CmdNone; i++) {
            if (gToolbarButtons[i].cmdId == cmdId) {
                found = &gToolbarButtons[i];
                break;
            }
        }
        for (int i = 0; !found && i < dimof(gOptionalToolbarButtons) && cmdId != CmdNone; i++) {
            if (gOptionalToolbarButtons[i].cmdId == cmdId) {
                found = &gOptionalToolbarButtons[i];
            }
        }
        if (!found) {
            logf("ToolbarCustomLayout: no built-in toolbar button for '%s'\n", tok);
            continue;
        }
        addButton(*found);
    }
    if (gLayoutButtonsCount == 0) {
        logf("ToolbarCustomLayout: nothing usable in '%s', using the standard layout\n", setting);
        useDefaultLayout();
    }
}

ToolbarButtonInfo& GetToolbarButtonInfoByIdx(int idx) {
    if (idx < gLayoutButtonsCount) {
        return gLayoutButtons[idx];
    }
    return gCustomButtons[idx - gLayoutButtonsCount];
}

//--- the Customize Toolbar dialog (CmdCustomizeToolbar)

static const ToolbarButtonInfo* FindBuiltInToolbarButton(int id) {
    for (const ToolbarButtonInfo& tbi : gToolbarButtons) {
        if (tbi.cmdId == id) {
            return &tbi;
        }
    }
    for (const ToolbarButtonInfo& tbi : gOptionalToolbarButtons) {
        if (tbi.cmdId == id) {
            return &tbi;
        }
    }
    return nullptr;
}

// what the dialog's rows say: the button's tooltip, translated
TempStr ToolbarItemTitleTemp(int id) {
    if (id == kToolbarSeparatorId) {
        return str::JoinTemp(StrL("\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80 "), Tr("Separator"),
                             StrL(" \xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80"));
    }
    if (id == PageInfoId) {
        return str::DupTemp(Tr("Page Number"));
    }
    const ToolbarButtonInfo* tbi = FindBuiltInToolbarButton(id);
    if (!tbi) {
        return str::DupTemp(GetCommandName(id));
    }
    TempStr s = trans::GetTranslation(tbi->toolTip);
    // "Rotate &Left" shows as "Rotate Left"
    return ParseMenuAccelTextTemp(s).display;
}

const char* ToolbarItemIcon(int id) {
    const ToolbarButtonInfo* tbi = FindBuiltInToolbarButton(id);
    return tbi ? tbi->icon : nullptr;
}

// the name ToolbarCustomLayout uses for it
static Str ToolbarItemLayoutName(int id) {
    if (id == kToolbarSeparatorId) {
        return StrL("|");
    }
    if (id == PageInfoId) {
        return StrL("PageInfo");
    }
    return GetCommandName(id);
}

static void DefaultToolbarItems(Vec<int>& out) {
    VecReset(out);
    for (const ToolbarButtonInfo& tbi : gToolbarButtons) {
        VecAppend(out, tbi.cmdId);
    }
}

// built-in buttons not on the toolbar; a separator can always be added
static void CustomizeToolbarRebuildAvailable(CustomizeToolbarModel* m) {
    VecReset(m->available);
    VecAppend(m->available, kToolbarSeparatorId);
    for (const ToolbarButtonInfo& tbi : gToolbarButtons) {
        if (tbi.cmdId != kToolbarSeparatorId && !VecContains(m->toolbar, tbi.cmdId)) {
            VecAppend(m->available, tbi.cmdId);
        }
    }
    for (const ToolbarButtonInfo& tbi : gOptionalToolbarButtons) {
        if (!VecContains(m->toolbar, tbi.cmdId)) {
            VecAppend(m->available, tbi.cmdId);
        }
    }
    int n = len(m->available);
    if (m->availSel >= n) {
        m->availSel = n - 1;
    }
}

void CustomizeToolbarInit(CustomizeToolbarModel* m) {
    PopulateToolbarLayout();
    VecReset(m->toolbar);
    for (int i = 0; i < gLayoutButtonsCount; i++) {
        VecAppend(m->toolbar, gLayoutButtons[i].cmdId);
    }
    m->toolbarSel = len(m->toolbar) > 0 ? 0 : -1;
    m->availSel = 0;
    CustomizeToolbarRebuildAvailable(m);
}

static bool IsValidSel(const Vec<int>& v, int sel) {
    return sel >= 0 && sel < len(v);
}

bool CustomizeToolbarCanAdd(CustomizeToolbarModel* m) {
    return IsValidSel(m->available, m->availSel) && len(m->toolbar) < kMaxLayoutButtons;
}

bool CustomizeToolbarCanRemove(CustomizeToolbarModel* m) {
    return IsValidSel(m->toolbar, m->toolbarSel);
}

bool CustomizeToolbarCanMove(CustomizeToolbarModel* m, int dir) {
    return IsValidSel(m->toolbar, m->toolbarSel) && IsValidSel(m->toolbar, m->toolbarSel + dir);
}

// below the selected toolbar entry, else at the end
static void CustomizeToolbarInsert(CustomizeToolbarModel* m, int id) {
    if (len(m->toolbar) >= kMaxLayoutButtons) {
        return;
    }
    int pos = IsValidSel(m->toolbar, m->toolbarSel) ? m->toolbarSel + 1 : len(m->toolbar);
    VecInsertAt(m->toolbar, pos, id);
    m->toolbarSel = pos;
}

void CustomizeToolbarAdd(CustomizeToolbarModel* m) {
    if (!CustomizeToolbarCanAdd(m)) {
        return;
    }
    CustomizeToolbarInsert(m, m->available[m->availSel]);
    // the next one moves up into the selection, so Add can be pressed again
    CustomizeToolbarRebuildAvailable(m);
}

void CustomizeToolbarAddSeparator(CustomizeToolbarModel* m) {
    CustomizeToolbarInsert(m, kToolbarSeparatorId);
}

void CustomizeToolbarRemove(CustomizeToolbarModel* m) {
    if (!CustomizeToolbarCanRemove(m)) {
        return;
    }
    int id = m->toolbar[m->toolbarSel];
    VecRemoveAt(m->toolbar, m->toolbarSel);
    int n = len(m->toolbar);
    if (m->toolbarSel >= n) {
        m->toolbarSel = n - 1;
    }
    CustomizeToolbarRebuildAvailable(m);
    // the removed button is selected where it went back to
    int idx = VecFind(m->available, id);
    if (id != kToolbarSeparatorId && idx >= 0) {
        m->availSel = idx;
    }
}

void CustomizeToolbarMove(CustomizeToolbarModel* m, int dir) {
    if (!CustomizeToolbarCanMove(m, dir)) {
        return;
    }
    int a = m->toolbarSel;
    int b = a + dir;
    int tmp = m->toolbar[a];
    m->toolbar[a] = m->toolbar[b];
    m->toolbar[b] = tmp;
    m->toolbarSel = b;
}

void CustomizeToolbarReset(CustomizeToolbarModel* m) {
    DefaultToolbarItems(m->toolbar);
    m->toolbarSel = 0;
    m->availSel = 0;
    CustomizeToolbarRebuildAvailable(m);
}

// the ToolbarCustomLayout value; empty for the default layout, so that it
// keeps following what later versions make the default
TempStr CustomizeToolbarLayoutTemp(CustomizeToolbarModel* m) {
    Vec<int> def;
    DefaultToolbarItems(def);
    bool isDefault = len(def) == len(m->toolbar);
    for (int i = 0; isDefault && i < len(def); i++) {
        isDefault = def[i] == m->toolbar[i];
    }
    VecReset(def);
    if (isDefault) {
        return {};
    }
    if (len(m->toolbar) == 0) {
        // nothing at all would mean the default layout
        return str::DupTemp(StrL("|"));
    }
    str::Builder out;
    for (int i = 0; i < len(m->toolbar); i++) {
        if (i > 0) {
            out.Append(StrL(" "));
        }
        out.Append(ToolbarItemLayoutName(m->toolbar[i]));
    }
    return ToStrTemp(out);
}

// 3.7 pre-releases listed Read Aloud by default but also required a separate
// opt-in. Preserve the buttons that were visible when retiring that switch (#6817).
void MigrateReadAloudToolbar(bool show) {
    Str& layout = gSettings->toolbarCustomLayout;
    if (str::IsEmptyOrWhiteSpace(layout)) {
        if (show) {
            CustomizeToolbarModel m;
            DefaultToolbarItems(m.toolbar);
            m.toolbarSel = VecFind(m.toolbar, (int)CmdToggleAutoOcr);
            CustomizeToolbarInsert(&m, CmdToggleReadAloud);
            str::ReplaceWithCopy(&layout, CustomizeToolbarLayoutTemp(&m));
        }
        return;
    }
    if (show) {
        return; // respect an explicit layout, including one that omitted the button
    }
    StrVec names;
    SplitToolbarLayout(&names, layout);
    int n = len(names);
    for (int i = n - 1; i >= 0; i--) {
        Str name = names[i];
        str::TrimWSInPlace(name, str::TrimOpt::Both);
        if (GetCommandIdByName(name) == CmdToggleReadAloud) {
            names.RemoveAt(i);
        }
    }
    if (len(names) != n) {
        // As in CustomizeToolbarLayoutTemp, "|" represents an empty toolbar.
        str::ReplaceWithCopy(&layout, names.IsEmpty() ? StrL("|") : JoinTemp(&names, StrL(" ")));
    }
}

void CustomizeToolbarApply(CustomizeToolbarModel* m) {
    TempStr layout = CustomizeToolbarLayoutTemp(m);
    logf("CustomizeToolbarApply: '%s'\n", layout);
    if (!str::Eq(gSettings->toolbarCustomLayout, layout)) {
        str::ReplaceWithCopy(&gSettings->toolbarCustomLayout, layout);
    }
    ScheduleSaveSettings();
    RebuildToolbarsForLayout();
}

// for -dbg-control TestCustomizeToolbar: both lists, '*' marks the selected row
TempStr CustomizeToolbarStateTemp(CustomizeToolbarModel* m) {
    str::Builder out;
    out.Append(StrL("available:"));
    for (int i = 0; i < len(m->available); i++) {
        out.Append(fmt(" %s%s", i == m->availSel ? StrL("*") : StrL(""), ToolbarItemLayoutName(m->available[i])));
    }
    out.Append(StrL("\ntoolbar:"));
    for (int i = 0; i < len(m->toolbar); i++) {
        out.Append(fmt(" %s%s", i == m->toolbarSel ? StrL("*") : StrL(""), ToolbarItemLayoutName(m->toolbar[i])));
    }
    out.Append(fmt("\nlayout: %s\n", CustomizeToolbarLayoutTemp(m)));
    return ToStrTemp(out);
}

void TogglePdfAnnotationsToolbar(MainWindow* win) {
    if (!win) {
        return;
    }
    SetPdfAnnotationsToolbarEnabled(win, !win->pdfAnnotationsToolbarEnabled);
}

void EnablePdfAnnotationsToolbar(MainWindow* win) {
    SetPdfAnnotationsToolbarEnabled(win, true);
}

bool ShouldShowToolbar(MainWindow* win) {
    if (win->InPresentation() || win->isQuickLook) {
        return false;
    }
#if OS_WASM
    // the tab strip and its menu button replace the toolbar on Home
    if (win->IsCurrentTabAbout() && TabsAreVisible(win)) {
        return false;
    }
#endif
    int mode = ToolbarModeForWindow(win);
    return mode == kToolbarShow;
}

bool ShouldOverlayToolbar(MainWindow* win) {
    if (win->InPresentation() || win->isQuickLook) {
        return false;
    }
    if (ToolbarModeForWindow(win) != kToolbarOverlay) {
        return false;
    }
    // don't float the overlay toolbar over the home / about page (only the
    // pinned "show" mode shows a toolbar there)
    if (win->IsCurrentTabAbout()) {
        return false;
    }
    return true;
}

// the color a button makes annotations in is always one of the presets, so
// its drop-down can show it; one set some other way joins the list
void EnsureAnnotPresetColor(int cmdId, Color col) {
    Str* list = AnnotPresetColorList(cmdId);
    if (!list || col == kColorUnset) {
        return;
    }
    Vec<Color> colors;
    AnnotPresetColors(cmdId, colors);
    for (Color c : colors) {
        if (SameColorAndAlpha(c, col)) {
            return;
        }
    }
    VecAppend(colors, col);
    str::ReplaceWithCopy(list, SerializeColorList(colors));
    ScheduleSaveSettings();
}

ToolbarButtonInfo gPdfAnnotationButtons[] = {
    {gIconAnnotHighlightBrush, CmdAnnotationHighlightBrush, TrN("Highlighter: select text to highlight it")},
    {gIconInkMarker, CmdInkHighlighter, TrN("Freehand Highlighter")},
    {gIconAnnotInk, CmdCreateAnnotInk, TrN("Ink")},
    {gIconInkEraser, CmdInkEraser, TrN("Ink Eraser")},
    {gIconAnnotHighlight, CmdCreateAnnotHighlight, TrN("Highlight Selection")},
    {gIconAnnotUnderline, CmdCreateAnnotUnderline, TrN("Underline")},
    {gIconAnnotSquiggly, CmdCreateAnnotSquiggly, TrN("Squiggly")},
    {gIconAnnotStrikeOut, CmdCreateAnnotStrikeOut, TrN("Strike Out")},
    {nullptr, 0, {}},
    {gIconAnnotText, CmdCreateAnnotText, TrN("Text")},
    {gIconAnnotFreeText, CmdCreateAnnotFreeText, TrN("Free Text")},
    {nullptr, 0, {}},
    {gIconAnnotLine, CmdCreateAnnotLine, TrN("Line")},
    {gIconAnnotPolyLine, CmdCreateAnnotPolyLine, TrN("Polyline")},
    {gIconAnnotSquare, CmdCreateAnnotSquare, TrN("Square")},
    {gIconAnnotCircle, CmdCreateAnnotCircle, TrN("Circle")},
    {gIconAnnotPolygon, CmdCreateAnnotPolygon, TrN("Polygon")},
    {nullptr, 0, {}},
    {gIconAnnotRedact, CmdCreateAnnotRedact, TrN("Redact")},
    {gIconApplyRedactions, CmdApplyRedactions, TrN("Apply Redactions")},
    {gIconAnnotStamp, CmdCreateAnnotStamp, TrN("Stamp")},
    {gIconAnnotCaret, CmdCreateAnnotCaret, TrN("Caret")},
    {gIconAnnotFileAttachment, CmdCreateAnnotFileAttachment, TrN("File Attachment")},
    {nullptr, 0, {}},
    {gIconUndo, CmdUndo, TrN("Undo")},
    {gIconRedo, CmdRedo, TrN("Redo")},
    {nullptr, 0, {}},
    {gIconFindAnnotation, CmdFindAnnotation, TrN("Find Annotation")},
    {nullptr, 0, {}},
    // the tooltip names the file, see ToolbarUpdateStateForWindow. Hovering it
    // opens a drop-down with the other two ways to end an editing session
    {gIconSave, CmdSaveAnnotations, TrN("Save changes to existing PDF")},
};

const int kPdfAnnotationButtonsCount = dimofi(gPdfAnnotationButtons);

bool ToolbarHasSplitMenu(int cmdId) {
    return cmdId == CmdToggleReadAloud || cmdId == CmdToggleAutoOcr;
}

// some commands are only avialble in certain contexts
// we remove toolbar buttons for un-availalbe commands
bool IsCmdAvailable(MainWindow* win, int cmdId, AppCommandCtx* ctx) {
    switch (cmdId) {
        case CmdNextTab:
        case CmdPrevTab:
        case CmdTabOverview:
            // Keep the buttons in place when only one tab is open.
            return SettingsUseTabs();
        case CmdZoomFitWidthAndContinuous:
        case CmdZoomFitPageAndSinglePage:
        case CmdRotateLeft:
        case CmdRotateRight:
            return !IsBrowserDocController(win->ctrl);
        case CmdFindFirst:
            // CHM has its own find bar even though NeedsFindUI() is false for
            // it; show the Search button so it's reachable
            return NeedsFindUI(win) || IsBrowserDocController(win->ctrl);
        case CmdFindNext:
        case CmdFindPrev:
        case CmdFindToggleMatchCase:
        case CmdFindToggleMatchWholeWord:
            return NeedsFindUI(win);
        case CmdFindToggleWildcards:
            return win->AsFixed() && NeedsFindUI(win);
        case CmdToggleReadAloud:
            return TtsIsAvailable();
        case PageInfoId:
            return true;
    }
    // Toolbar buttons stay visible (but disabled) when no document is open, so
    // decide visibility as if a document were loaded; otherwise the no-document
    // gate in GetCommandVisibility would remove them.
    bool savedLoaded = ctx->isDocLoaded;
    ctx->isDocLoaded = true;
    bool remove, disable;
    GetCommandIdState(ctx, cmdId, &remove, &disable);
    ctx->isDocLoaded = savedLoaded;
    return !remove;
}

bool IsCmdEnabled(MainWindow* win, int cmdId, AppCommandCtx* ctx) {
    switch (cmdId) {
        case CmdNextTab:
        case CmdPrevTab:
            return SettingsUseTabs() && win->TabCount() > 1;
        case CmdTabOverview:
            return SettingsUseTabs() && HasOpenedDocuments(win);
        case CmdNextTabSmart:
        case CmdPrevTabSmart:
            return SettingsUseTabs();
        case PageInfoId:
            return true;
    }

    bool remove, disable;
    GetCommandIdState(ctx, cmdId, &remove, &disable);
    if (remove || disable) {
        return false;
    }
    switch (cmdId) {
        case CmdOpenFile:
        case CmdOpenFileNoHistory:
            if (!CanAccessDisk()) {
                return false;
            }
            break;
        case CmdPrint:
            if (!HasPermission(Perm::PrinterAccess)) {
                return false;
            }
            break;
    }

    // if no file is open, only enable buttons for commands that don't require a document
    // (custom toolbar buttons use a custom command id, the original command decides)
    // https://github.com/sumatrapdfreader/sumatrapdf/issues/5657
    if (!win->IsDocLoaded()) {
        return CmdWorksWithoutDocument(OriginalCommandId(cmdId));
    }

    switch (cmdId) {
        case CmdOpenFile:
        case CmdOpenFileNoHistory:
            // opening different files isn't allowed in plugin mode
            return !gPluginMode;

#ifndef DISABLE_DOCUMENT_RESTRICTIONS
        case CmdPrint:
            return !win->AsFixed() || win->AsFixed()->GetEngine()->AllowsPrinting();
#endif

        case CmdFindFirst:
            return NeedsFindUI(win) || IsBrowserDocController(win->ctrl);

        case CmdFindNext:
        case CmdFindPrev: {
            // Need non-empty find text (findEdit is the active bar or floating window edit).
            if (FindEditTextLen(win) == 0) {
                return false;
            }
            // When we already know there are zero matches, disable next/prev.
            // Unknown count (scan pending / not started) still allows searching.
            if (win->ctrl && win->ctrl->CanFindInPage()) {
                return win->browserFindTotal != 0;
            }
            if (win->findCountValid && len(win->findCountPositions) == 0) {
                return false;
            }
            return true;
        }

        case CmdGoToNextPage:
            return win->ctrl->CurrentPageNo() < win->ctrl->PageCount();
        case CmdGoToPrevPage:
            return win->ctrl->CurrentPageNo() > 1;

        case CmdNavigateBack:
            return win->ctrl->CanNavigate(-1);
        case CmdNavigateForward:
            return win->ctrl->CanNavigate(1);

        default:
            return true;
    }
}

void AnnotColorsPicked(AnnotColorsTarget* target, ChangeColorsArgs* args) {
    Str* list = AnnotPresetColorList(target->cmdId);
    if (args->colorsChanged && list) {
        str::ReplaceWithCopy(list, SerializeColorList(args->colors));
        ScheduleSaveSettings();
    }
    if (args->didSelect && args->color != kColorUnset) {
        if (target->onPick.IsValid()) {
            target->onPick.Call(args->color);
        } else {
            SetAnnotPresetColor(target->cmdId, args->color);
        }
    }
    delete target;
}
