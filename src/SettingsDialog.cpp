/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "AppSettings.h"
#include "MainWindow.h"
#include "FileHistory.h"
#include "FileThumbnails.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "AppTools.h"
#include "Translations.h"
#include "DarkMode.h"
#include "Installer.h"
#include "RegistryPreview.h"
#include "RegistrySearchFilter.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

//   View
//   Default Layout:  [Automatic        v]
//   Default Zoom:    [Fit Page         v]
//   [ ] Show the bookmarks sidebar when available
//   [ ] Remember these settings for each document
//   ---------------------------------------------- hairline
//   Advanced
//   [ ] Use tabs
//   [ ] Automatically check for updates
//   [ ] Remember opened files
//   ---------------------------------------------- hairline
//   Set inverse search command line      (with TeX enhancements)
//   Enter the command line to invoke ...
//   [code -g "%f:%l"                     v]
//                                    [Cancel] [OK]
constexpr int kSettingsDlgDx = 480;
struct SettingsWnd : WindowBase {
    ~SettingsWnd() override = default;

    MainWindow* win = nullptr;
    Vec<float> zoomLevels;
    float startZoom = 0;
    bool showInverseSearch = false;

    VirtText* labelView = nullptr;
    VirtText* labelLayout = nullptr;
    VirtText* labelZoom = nullptr;
    VirtText* labelAdvanced = nullptr;
    VirtText* labelInverse = nullptr;
    VirtText* labelCmdLine = nullptr;

    DropDown* dropLayout = nullptr;
    DropDown* dropZoom = nullptr;
    DropDown* dropInverse = nullptr;

    Checkbox* chkShowToc = nullptr;
    Checkbox* chkRememberState = nullptr;
    Checkbox* chkUseTabs = nullptr;
    Checkbox* chkCheckUpdates = nullptr;
    Checkbox* chkRememberOpened = nullptr;

    VirtButton* btnCancel = nullptr;
    VirtButton* btnOk = nullptr;

    bool Create(MainWindow* win);
    void OnLanguageChanged() override;
    void FillLayout(int selected = -1);
    void FillZoom();
    void FillInverse();
    float SelectedZoom();
    void OnRememberOpenedChanged();

    void OnCancel(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
};

static SettingsWnd* gSettingsWnd = nullptr;

static void ClearSettingsWnd() {
    gSettingsWnd = nullptr;
}

void SettingsWnd::OnLanguageChanged() {
    labelLayout->padding.left = labelLayout->padding.right = 0;
    labelZoom->padding.left = labelZoom->padding.right = 0;
    Vec<VirtText*> labels;
    VecAppend(labels, labelLayout);
    VecAppend(labels, labelZoom);
    AlignDlgLabels(labels);
    FillLayout(CbGetCurrentSelection(dropLayout));
    StrVec items;
    for (float z : zoomLevels) items.Append(ZoomLevelStrExact(z));
    int sel = CbGetCurrentSelection(dropZoom);
    if (sel < 0) {
        dropZoom->SetItemsKeepText(items);
    } else {
        dropZoom->SetItems(items);
        CbSetCurrentSelection(dropZoom, sel);
    }
}

void SettingsWnd::FillLayout(int selected) {
    if (!dropLayout) {
        return;
    }
    StrVec items;
    items.Append(Tr("Automatic"));
    items.Append(Tr("Single Page"));
    items.Append(Tr("Facing"));
    items.Append(Tr("Book View"));
    items.Append(Tr("Continuous"));
    items.Append(Tr("Continuous Facing"));
    items.Append(Tr("Continuous Book View"));
    items.Append(Tr("Page Aspect"));
    dropLayout->SetItems(items);
    int sel = 0;
    if (gSettings && IsPageAspectDisplayMode(gSettings->defaultDisplayMode)) {
        sel = len(items) - 1;
    } else if (gSettings) {
        sel = (int)gSettings->defaultDisplayModeEnum - (int)DisplayMode::Automatic;
    }
    if (sel < 0 || sel >= len(items)) {
        sel = 0;
    }
    CbSetCurrentSelection(dropLayout, selected >= 0 ? selected : sel);
}

void SettingsWnd::FillZoom() {
    if (!dropZoom) {
        return;
    }
    startZoom = gSettings ? gSettings->defaultZoomFloat : 0;
    CollectZoomLevels(zoomLevels, false);
    StrVec items;
    for (float z : zoomLevels) {
        items.Append(ZoomLevelStrExact(z));
    }
    dropZoom->SetItems(items);
    int sel = -1;
    for (int i = 0; i < len(zoomLevels); i++) {
        if (zoomLevels[i] == startZoom) {
            sel = i;
            break;
        }
    }
    if (sel >= 0) {
        CbSetCurrentSelection(dropZoom, sel);
    } else {
        dropZoom->SetText(fmt("%.0f%%", startZoom));
    }
}

void SettingsWnd::FillInverse() {
    if (!dropInverse) {
        return;
    }
    StrVec items;
    Str cmdLine = gSettings ? gSettings->inverseSearchCmdLine : Str{};
    CollectInverseSearchCommands(items, cmdLine);
    if (len(cmdLine) == 0 && len(items) > 0) {
        cmdLine = items[0];
    }
    dropInverse->SetItems(items);
    if (len(cmdLine) == 0) {
        return;
    }
    int idx = items.Find(cmdLine);
    if (idx >= 0) {
        CbSetCurrentSelection(dropInverse, idx);
    } else {
        dropInverse->SetText(cmdLine);
    }
}

// Selected list entry, or a typed number (empty / non-numeric keeps startZoom).
float SettingsWnd::SelectedZoom() {
    int idx = CbGetCurrentSelection(dropZoom);
    if (idx >= 0 && idx < len(zoomLevels)) {
        float z = zoomLevels[idx];
        return z == 0 ? startZoom : z;
    }
    TempStr text = dropZoom ? dropZoom->GetTextTemp() : Str{};
    return ParseZoomText(text, zoomLevels, startZoom);
}

void SettingsWnd::OnRememberOpenedChanged() {
    if (!chkRememberState) {
        return;
    }
    bool on = chkRememberOpened && chkRememberOpened->IsChecked();
    chkRememberState->SetIsEnabled(on && !IsSettingEnforced(&gSettings->rememberStatePerDocument));
}

void SettingsWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

void SettingsWnd::OnOk(VirtMouseEvent*) {
    if (!gSettings) {
        ScheduleDelete();
        return;
    }
    SettingsApplyState before = GetSettingsApplyState();
    int layoutIdx = IsSettingEnforced(&gSettings->defaultDisplayMode) ? -1 : CbGetCurrentSelection(dropLayout);
    int nLayout = dropLayout ? len(dropLayout->items) : 0;
    if (layoutIdx >= 0 && nLayout > 0 && layoutIdx == nLayout - 1) {
        str::ReplaceWithCopy(&gSettings->defaultDisplayMode, StrL("page aspect"));
        gSettings->defaultDisplayModeEnum = DisplayMode::Automatic;
    } else if (layoutIdx >= 0) {
        gSettings->defaultDisplayModeEnum = (DisplayMode)(layoutIdx + (int)DisplayMode::Automatic);
        str::ReplaceWithCopy(&gSettings->defaultDisplayMode, DisplayModeToString(gSettings->defaultDisplayModeEnum));
    }
    if (!IsSettingEnforced(&gSettings->defaultZoom)) {
        gSettings->defaultZoomFloat = SelectedZoom();
    }
    if (chkShowToc && !IsSettingEnforced(&gSettings->showToc)) {
        gSettings->showToc = chkShowToc->IsChecked();
    }
    if (chkRememberState && !IsSettingEnforced(&gSettings->rememberStatePerDocument)) {
        gSettings->rememberStatePerDocument = chkRememberState->IsChecked();
    }
    if (chkUseTabs && !IsSettingEnforced(&gSettings->useTabs)) {
        gSettings->useTabs = chkUseTabs->IsChecked();
    }
    if (chkCheckUpdates && !IsSettingEnforced(&gSettings->checkForUpdates)) {
        gSettings->checkForUpdates = chkCheckUpdates->IsChecked();
    }
    if (chkRememberOpened && !IsSettingEnforced(&gSettings->rememberOpenedFiles)) {
        gSettings->rememberOpenedFiles = chkRememberOpened->IsChecked();
    }
    if (showInverseSearch && dropInverse && !IsSettingEnforced(&gSettings->inverseSearchCmdLine)) {
        TempStr tmp = dropInverse->GetTextTemp();
        str::ReplaceWithCopy(&gSettings->inverseSearchCmdLine, tmp);
    }

    if (!SettingsRememberOpenedFiles()) {
        FileHistoryClear(false);
        EmptyThumbnailCacheDirectory();
    }
    UpdateDocumentColors();
    // Queue dialog deletion before the tab transition can close its owner.
    ScheduleDelete();
    ApplyChangedSettingsAndRelayout(before);
    ScheduleSaveSettings();
    MaybeRedrawHomePage();
}

static void OnClose(WindowBase::CloseEvent* /*ev*/) {
    if (gSettingsWnd) {
        gSettingsWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent* /*ev*/) {
    if (gSettingsWnd) {
        gSettingsWnd->ScheduleDelete();
    }
}

static DropDown* MakeDropDown(HWND parent, PlatformFont* font, bool isRtl, bool editable) {
    DropDown::CreateArgs args;
    args.parent = parent;
    args.font = font;
    args.isRtl = isRtl;
    args.isEditable = editable;
    auto* c = new DropDown();
    c->Create(args);
    return c;
}

bool SettingsWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    showInverseSearch = gSettings && gSettings->enableTeXEnhancements && CanAccessDisk();
    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    PlatformFont* fontMeta = DlgUiFont(kToolDlgMetaFontPx);
    SetFont(fontText);
    bool isRtl = IsUIRtl();
    if (!CreateToolDialog(this, nullptr, TrD("Settings"), fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    auto newSection = [&]() {
        auto* box = new VBox();
        box->alignCross = CrossAxisAlign::Stretch;
        return box;
    };
    auto header = [&](DlgText text) { return NewDlgLabel(text, fontMeta, colMuted, kToolDlgRowDy); };
    auto addCheck = [&](VBox* box, Checkbox* c) {
        HBox* row = NewDlgFieldRow();
        row->AddChild(c);
        box->AddChild(row);
    };
    bool sett = gSettings != nullptr;

    //[ ACCESSKEY_GROUP Settings Dialog
    VBox* view = newSection();
    labelView = header(TrD("View"));
    view->AddChild(labelView);
    {
        HBox* row = NewDlgFieldRow();
        labelLayout = NewDlgLabel(TrD("Default &Layout:"), fontText, colMuted, kToolDlgRowDy, true);
        row->AddChild(labelLayout);
        dropLayout = MakeDropDown(hwnd, fontText, isRtl, false);
        row->AddChild(dropLayout, 1);
        view->AddChild(row);

        row = NewDlgFieldRow();
        labelZoom = NewDlgLabel(TrD("Default &Zoom:"), fontText, colMuted, kToolDlgRowDy, true);
        row->AddChild(labelZoom);
        dropZoom = MakeDropDown(hwnd, fontText, isRtl, true);
        row->AddChild(dropZoom, 1);
        view->AddChild(row);

        Vec<VirtText*> labels;
        VecAppend(labels, labelLayout);
        VecAppend(labels, labelZoom);
        AlignDlgLabels(labels);
        FillLayout();
        FillZoom();
    }
    chkShowToc =
        NewDlgCheckbox(hwnd, TrD("Show the &bookmarks sidebar when available"), fontText, sett && gSettings->showToc);
    addCheck(view, chkShowToc);
    chkRememberState = NewDlgCheckbox(hwnd, TrD("&Remember these settings for each document"), fontText,
                                      sett && gSettings->rememberStatePerDocument);
    if (sett && !gSettings->rememberOpenedFiles) {
        chkRememberState->SetIsEnabled(false);
    }
    addCheck(view, chkRememberState);
    vbox->AddChild(NewDlgSection(view));
    vbox->AddChild(new VirtLine());

    VBox* advanced = newSection();
    labelAdvanced = header(TrD("Advanced"));
    advanced->AddChild(labelAdvanced);
    chkUseTabs = NewDlgCheckbox(hwnd, TrD("Use &tabs"), fontText, sett && gSettings->useTabs);
    addCheck(advanced, chkUseTabs);
    chkCheckUpdates =
        NewDlgCheckbox(hwnd, TrD("Automatically check for &updates"), fontText, sett && gSettings->checkForUpdates);
    if (!HasPermission(Perm::InternetAccess)) {
        chkCheckUpdates->SetIsEnabled(false);
    }
    addCheck(advanced, chkCheckUpdates);
    chkRememberOpened =
        NewDlgCheckbox(hwnd, TrD("Remember &opened files"), fontText, sett && gSettings->rememberOpenedFiles);
    chkRememberOpened->onStateChanged = MkMethod0<SettingsWnd, &SettingsWnd::OnRememberOpenedChanged>(this);
    addCheck(advanced, chkRememberOpened);
    vbox->AddChild(NewDlgSection(advanced));

    if (showInverseSearch) {
        vbox->AddChild(new VirtLine());
        VBox* inverse = newSection();
        labelInverse = header(TrD("Set inverse search command line"));
        inverse->AddChild(labelInverse);
        labelCmdLine = NewDlgLabel(TrD("Enter the command line to invoke when you double-click on the PDF document:"),
                                   fontText, colMuted, kToolDlgRowDy);
        inverse->AddChild(labelCmdLine);
        dropInverse = MakeDropDown(hwnd, fontText, isRtl, true);
        inverse->AddChild(new Padding(dropInverse, DpiScaledInsets(0, 0, kToolDlgFilesPadDy, 0)));
        vbox->AddChild(NewDlgSection(inverse));
        FillInverse();
    }
    if (sett && chkRememberState && IsSettingEnforced(&gSettings->rememberStatePerDocument)) {
        chkRememberState->SetIsEnabled(false);
    }
    if (sett && chkRememberOpened && IsSettingEnforced(&gSettings->rememberOpenedFiles)) {
        chkRememberOpened->SetIsEnabled(false);
    }
    if (sett && chkUseTabs && IsSettingEnforced(&gSettings->useTabs)) {
        chkUseTabs->SetIsEnabled(false);
    }
    if (sett && chkShowToc && IsSettingEnforced(&gSettings->showToc)) {
        chkShowToc->SetIsEnabled(false);
    }
    if (sett && chkCheckUpdates && IsSettingEnforced(&gSettings->checkForUpdates)) {
        chkCheckUpdates->SetIsEnabled(false);
    }
    if (sett && dropLayout && IsSettingEnforced(&gSettings->defaultDisplayMode)) {
        EnableWindow(dropLayout->hwnd, FALSE);
    }
    if (sett && dropZoom && IsSettingEnforced(&gSettings->defaultZoom)) {
        EnableWindow(dropZoom->hwnd, FALSE);
    }
    if (sett && dropInverse && IsSettingEnforced(&gSettings->inverseSearchCmdLine)) {
        EnableWindow(dropInverse->hwnd, FALSE);
    }
    //] ACCESSKEY_GROUP Settings Dialog

    btnCancel = NewDlgButton(hwnd, TrD("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<SettingsWnd, VirtMouseEvent*, &SettingsWnd::OnCancel>(this);
    btnOk = NewDlgButton(hwnd, TrD("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<SettingsWnd, VirtMouseEvent*, &SettingsWnd::OnOk>(this);
    vbox->AddChild(NewDlgFooter(btnCancel, btnOk));
    layout = vbox;

    SizeToLayout(this, layout, DpiScale(kSettingsDlgDx), 0, win ? win->hwndFrame : nullptr);
    UpdateTheme();

    SetIsVisible(true);
    if (dropLayout) {
        HwndSetFocus(dropLayout->hwnd);
    }
    return true;
}

void ShowSettingsDialog(MainWindow* win) {
    if (!HasPermission(Perm::SavePreferences)) {
        return;
    }
    if (gSettingsWnd) {
        HwndSetFocus(gSettingsWnd->hwnd);
        if (gSettingsWnd->dropLayout) {
            HwndSetFocus(gSettingsWnd->dropLayout->hwnd);
        }
        return;
    }
    auto* wnd = new SettingsWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearSettingsWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    bool ok = wnd->Create(win);
    if (!ok) {
        delete wnd;
        return;
    }
    gSettingsWnd = wnd;
}

struct FileAssociationsWnd : WindowBase {
    HWND owner = nullptr;
    Checkbox* search = nullptr;
    Checkbox* thumbnails = nullptr;
    VirtButton* apply = nullptr;
    VirtText* defaultsCaption = nullptr;
    VirtText* status = nullptr;
    Vec<VirtButton*> extensions;
    bool searchInstalled = false;
    bool thumbnailsInstalled = false;
    bool refreshWhenActive = false;

    bool Create(HWND parent);
    void RefreshApply();
    void RefreshDefaults();
    void OnActivate(ActivateEvent*);
    void OnChoose(VirtMouseEvent*);
    void OnApply(VirtMouseEvent*);
    void OnCancel(VirtMouseEvent*);
};

static Str FileAssociationCaption(bool any) {
    return any ? Tr("Make SumatraPDF default app for:")
               : Tr("SumatraPDF is already the default for its registered file types.");
}

struct ShellOptionsJob {
    char changes[2];
    bool success = false;
};

static FileAssociationsWnd* gFileAssociationsWnd;
static ShellOptionsJob* gShellOptionsJob;

void FileAssociationsWnd::RefreshApply() {
    bool enabled = !gShellOptionsJob && IsProcessAndOsArchSame();
    search->SetIsEnabled(enabled);
    thumbnails->SetIsEnabled(enabled);
    bool changed = search->IsChecked() != searchInstalled || thumbnails->IsChecked() != thumbnailsInstalled;
    SetDlgButtonEnabled(apply, DlgButtonStyle::Filled, enabled && changed);
}

void FileAssociationsWnd::RefreshDefaults() {
    StrVec missing;
    CollectAvailableFileTypes(missing);
    bool any = false;
    for (auto* button : extensions) {
        bool show = missing.Contains(button->s);
        button->SetVisibility(show ? Visibility::Visible : Visibility::Collapse);
        any |= show;
    }
    defaultsCaption->SetText(FileAssociationCaption(any));
    SizeToLayout(this, layout, DpiScale(kSettingsDlgDx), 0, owner);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void FileAssociationsWnd::OnActivate(ActivateEvent* ev) {
    if (ev->state != WA_INACTIVE && refreshWhenActive) {
        refreshWhenActive = false;
        RefreshDefaults();
    }
}

void FileAssociationsWnd::OnChoose(VirtMouseEvent* ev) {
    auto* button = static_cast<VirtButton*>(ev->target);
    refreshWhenActive = true;
    LaunchDefaultAppDialogForExtension(hwnd, button->s);
    if (gFileAssociationsWnd == this && !deleteScheduled && refreshWhenActive && GetForegroundWindow() == hwnd) {
        RefreshDefaults();
    }
}

static void FinishShellOptions(ShellOptionsJob* job) {
    gShellOptionsJob = nullptr;
    auto* wnd = gFileAssociationsWnd;
    if (wnd && !wnd->deleteScheduled) {
        wnd->searchInstalled = IsSearchFilterInstalled();
        wnd->thumbnailsInstalled = GetOurPreviewHandlers().thumbnails != 0;
        bool applied = job->success && (job->changes[0] == 'k' || (job->changes[0] == '1') == wnd->searchInstalled) &&
                       (job->changes[1] == 'k' || (job->changes[1] == '1') == wnd->thumbnailsInstalled);
        if (applied) {
            wnd->search->SetIsChecked(wnd->searchInstalled);
            wnd->thumbnails->SetIsChecked(wnd->thumbnailsInstalled);
        }
        wnd->status->SetText(applied ? StrL(" ") : Tr("Could not apply the Windows integration settings."));
        wnd->RefreshApply();
        wnd->DoLayout();
        InvalidateRect(wnd->hwnd, nullptr, FALSE);
    }
    delete job;
}

static void RunShellOptions(ShellOptionsJob* job) {
    job->success = ApplyShellOptions(Str(job->changes, dimofi(job->changes)));
    if (!uitask::Post(MkFunc0(FinishShellOptions, job))) {
        delete job;
    }
}

void FileAssociationsWnd::OnApply(VirtMouseEvent*) {
    if (gShellOptionsJob) {
        return;
    }
    bool wantSearch = search->IsChecked();
    bool wantThumbs = thumbnails->IsChecked();
    auto* job = new ShellOptionsJob{{wantSearch == searchInstalled ? 'k' : (wantSearch ? '1' : '0'),
                                     wantThumbs == thumbnailsInstalled ? 'k' : (wantThumbs ? '1' : '0')}};
    gShellOptionsJob = job;
    status->SetText(StrL(" "));
    RefreshApply();
    ThreadHandle worker = StartThread(MkFunc0(RunShellOptions, job), StrL("ApplyShellOptions"));
    if (!worker) {
        FinishShellOptions(job);
        return;
    }
    SafeCloseThreadHandle(&worker);
}

void FileAssociationsWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

bool FileAssociationsWnd::Create(HWND parent) {
    owner = parent;
    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    SetFont(font);
    Color textColor = ThemeWindowTextColor();
    if (!CreateToolDialog(this, parent, TrD("File Associations"), font, textColor,
                          ThemeWindowControlBackgroundColor())) {
        return false;
    }

    searchInstalled = IsSearchFilterInstalled();
    thumbnailsInstalled = GetOurPreviewHandlers().thumbnails != 0;
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    search = NewDlgCheckbox(hwnd, TrD("Let Windows Desktop Search &search PDF documents"), font, searchInstalled);
    thumbnails = NewDlgCheckbox(hwnd, TrD("Let Windows show &thumbnails of PDF documents"), font, thumbnailsInstalled);
    search->onStateChanged = MkMethod0<FileAssociationsWnd, &FileAssociationsWnd::RefreshApply>(this);
    thumbnails->onStateChanged = search->onStateChanged;
    col->AddChild(new Padding(search, DpiScaledInsets(4, kToolDlgPadDx)));
    col->AddChild(new Padding(thumbnails, DpiScaledInsets(4, kToolDlgPadDx)));

    StrVec missing;
    CollectAvailableFileTypes(missing);
    defaultsCaption = NewDlgCaption(FileAssociationCaption(len(missing) > 0), font, textColor);
    col->AddChild(defaultsCaption);
    auto* buttons = new Wrap();
    buttons->rtl = IsUIRtl();
    buttons->colGap = DpiScale(6);
    buttons->rowGap = DpiScale(6);
    for (Str ext : missing) {
        auto* button = NewDlgButton(hwnd, ext, font, DlgButtonStyle::Outline, false);
        button->onClick = MkMethod1<FileAssociationsWnd, VirtMouseEvent*, &FileAssociationsWnd::OnChoose>(this);
        buttons->AddChild(button);
        VecAppend(extensions, button);
    }
    col->AddChild(new Padding(buttons, DpiScaledInsets(6, kToolDlgPadDx, 0, kToolDlgPadDx)));
    status = NewDlgCaption(StrL(" "), font, textColor);
    col->AddChild(status);

    apply = NewDlgButton(hwnd, TrD("Apply"), font, DlgButtonStyle::Filled, true);
    apply->onClick = MkMethod1<FileAssociationsWnd, VirtMouseEvent*, &FileAssociationsWnd::OnApply>(this);
    auto* cancel = NewDlgButton(hwnd, TrD("Cancel"), font, DlgButtonStyle::Outline, false);
    cancel->onClick = MkMethod1<FileAssociationsWnd, VirtMouseEvent*, &FileAssociationsWnd::OnCancel>(this);
    col->AddChild(NewDlgFooter(cancel, apply));
    layout = col;
    RefreshApply();
    SizeToLayout(this, layout, DpiScale(kSettingsDlgDx), 0, parent);
    UpdateTheme();
    return true;
}

void ShowFileAssociations(MainWindow* win) {
    if (!win || !CanConfigureFileAssociations()) {
        return;
    }
    if (gFileAssociationsWnd) {
        HwndSetFocus(gFileAssociationsWnd->hwnd);
        return;
    }
    auto* wnd = new FileAssociationsWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void([] { gFileAssociationsWnd = nullptr; });
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>([](WindowBase::CloseEvent*) {
        if (gFileAssociationsWnd) {
            gFileAssociationsWnd->ScheduleDelete();
        }
    });
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>([](WindowBase::DestroyEvent*) {
        if (gFileAssociationsWnd) {
            gFileAssociationsWnd->ScheduleDelete();
        }
    });
    if (!wnd->Create(win->hwndFrame)) {
        delete wnd;
        return;
    }
    gFileAssociationsWnd = wnd;
    wnd->onActivate = MkMethod1<FileAssociationsWnd, WindowBase::ActivateEvent*, &FileAssociationsWnd::OnActivate>(wnd);
    wnd->SetIsVisible(true);
    if (!gForTesting) {
        RunModalWindow(wnd->hwnd, win->hwndFrame);
    }
}
