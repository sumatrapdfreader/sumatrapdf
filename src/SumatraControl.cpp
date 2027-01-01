/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"
#include "gui/win/WinGui.h"
#include "gui/win/WebView.h"
#include "gui/win/TabsCtrl.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"
#include "DocController.h"
#include "DocProperties.h"
#include "DocumentProperties.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "AppSettings.h"
#include "Flags.h"
#include "Installer.h"
#include "InstallerUtil.h"
#include "SumatraTest.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "ImageReplace.h"
#include "AnnotPlacement.h"
#include "Canvas.h"
#include "Tabs.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "TextSelection.h"
#include "Selection.h"
#include "SelectionHandlers.h"
#include "FileHistory.h"
#include "Favorites.h"
#include "SidebarPanel.h"
#include "PagePosition.h"
#include "SelectionTranslate.h"
#include "ImageSaveCropResize.h"
#include "base/GuessFileType.h"
#include "FindWindow.h"
#include "FindBar.h"
#include "Toolbar.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "SelectionToolbar.h"
#include "HomePage.h"
#include "Notifications.h"
#include "AIChatCommon.h"
#include "AIChatPanelCommon.h"
#include "SumatraDialogs.h"
#include "SumatraConfig.h"
#include "IssueReport.h"
#include "TabGroupsManage.h"
#include "PageGridDialogCommon.h"
#include "AnnotEditToolbar.h"
#include "AnnotTextPopup.h"
#include "AnnotFilterToolbar.h"
#include "Annotation.h"
#include "Menu.h"
#include "ContentHash.h"
#include "ServerFiles.h"
#include "EngineAll.h"
#include "EutlTrust.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "LayersUI.h"
#include "CommandPalette.h"
#include "PdfTools.h"
#include "MergePdf.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "MeasurementToolbar.h"
#include "NavFilesInFolder.h"
#include "PerfLog.h"
#include "BrightnessContrastDialogCommon.h"
#include "OpenFromUrlCommon.h"
#include "SumatraControl.h"
#include "SumatraControlCommon.h"
#include "StripGroups.h"

extern bool gIsStartup;
TempStr FindHistoryResultTemp(int* exitCodeOut);
TempStr LinkDestHighlightResultTemp(int* exitCodeOut);

static int FontHeight(PlatformFont* font) {
    return font ? PlatformFontLineHeight(font) : 0;
}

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
        WindowBase w;
        CreateCustomArgs args;
        args.visible = false;
        args.title = StrL("DPI test");
        w.CreateCustom(args);
        int layoutDpi = DpiGet();
        int windowDpi = w.GetDpi();
        int fontDy = FontHeight(GetDefaultGuiFont());
        w.Destroy();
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
    int aiClose = 0;
    if (win->aiChatHeader && win->aiChatHeader->ChildrenCount() > 1) {
        if (VirtCloseButton* b = AsVirtCloseButton(win->aiChatHeader->LayoutChildAt(1))) {
            aiClose = b->idealSize.dy;
        }
    }
    int findH = FindWindowFontHeight(win);
    if (findH <= 0) {
        findH = FindBarFontHeight(win);
    }
    int findBarDy = FindBarWindowHeight(win);
    SidebarPanel* top = win->sidebarTop;
    SidebarPanel* bottom = win->sidebarBottom;
    out.Append(fmt(
        "frame=%d current=%d home=%d tocIcon=%d tocEdit=%d tocClose=%d favClose=%d aiLabel=%d aiInput=%d "
        "aiCheckbox=%d aiClose=%d find=%d findBarDy=%d\n",
        win->frameDpi, DpiGet(), FontHeight(win->homeSearch ? win->homeSearch->GetFont() : nullptr),
        top ? top->viewBtns[(int)SidebarView::Bookmarks]->GetIdealSize().dy : 0,
        FontHeight(win->tocFilterEdit ? win->tocFilterEdit->GetFont() : nullptr), top ? top->closeBtn->idealSize.dy : 0,
        bottom ? bottom->closeBtn->idealSize.dy : 0, FontHeight(win->aiChatLabel ? win->aiChatLabel->font : nullptr),
        FontHeight(win->aiChatInput ? win->aiChatInput->GetFont() : nullptr),
        FontHeight(win->aiChatCheckbox ? win->aiChatCheckbox->GetFont() : nullptr), aiClose, findH, findBarDy));
    return finish(0);
}

// Silent add for -dbg-control tests (no name dialog, no settings flush).
void AddFavoriteSilent(MainWindow* win, int pageNo) {
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || len(tab->filePath) == 0 || !win->ctrl->ValidPageNo(pageNo)) {
        return;
    }
    Str path = tab->filePath;
    FileState* fs = FileHistoryFindByPath(path);
    if (!fs) {
        fs = NewFileState(path);
        FileHistoryAppend(fs);
    }
    if (!fs->favorites) {
        return;
    }
    TempStr storedPos = StoredPagePosForPageTemp(win->ctrl, pageNo);
    for (Favorite* fav : *fs->favorites) {
        if (str::Eq(fav->pageNo, storedPos)) {
            return;
        }
    }
    TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNo);
    TempStr plainLabel = fmt("%d", pageNo);
    bool needsLabel = pageLabel && !str::Eq(plainLabel, pageLabel) && !win->ctrl->HasChapters();
    Str pl = needsLabel ? pageLabel : Str{};
    Favorite* fn = NewFavorite(storedPos, {}, pl);
    DisplayModel* dm = win->AsFixed();
    if (dm && dm->GetScrollState().page == pageNo) {
        ScrollState ss = dm->GetScrollState();
        fn->scrollPos = PointF((float)ss.x, (float)ss.y);
    }
    VecAppend(*fs->favorites, fn);
    UpdateFavoritesTreeForAllWindows();
}

// Drive favorites on the already-open document for tests/issue-3744.ts.
// action: "add" | "goto" | "next" | "prev" | "page". pageNo is used by add/goto.
// orig has no favorites menu ids to report
bool ControlFavoritesMenu(MainWindow*, Str, TempStr*) {
    return false;
}

void ControlTogglePresentation(MainWindow* win) {
    ToggleFullScreen(win, win->AsFixed() != nullptr);
}

void ControlToggleFullScreen(MainWindow* win) {
    ToggleFullScreen(win, false);
}

// Reports sidebar vs canvas client x positions so tests can check SidebarOnOppositeSide.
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

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->hwndFrame) {
        return finish(StrL("NOTREADY no-window"), 2);
    }

    auto clientX = [&](HWND hwnd) -> int {
        if (!hwnd || !HwndIsVisible(hwnd)) {
            return -1;
        }
        // Report the physical left edge in either UI direction, as ng does.
        Rect frame = HwndMapLtrClientRectToScreen(win->hwndFrame, HwndClientRect(win->hwndFrame));
        return HwndWindowRect(hwnd).x - frame.x;
    };

    bool pref = gSettings && gSettings->sidebarOnOppositeSide;
    HWND top = win->sidebarTop ? win->sidebarTop->hwnd : nullptr;
    HWND bottom = win->sidebarBottom ? win->sidebarBottom->hwnd : nullptr;
    bool topVis = top && HwndIsVisible(top);
    bool bottomVis = bottom && HwndIsVisible(bottom);
    Str topView = win->sidebarTop ? SidebarViewToStr(win->sidebarTop->view) : StrL("none");
    Str bottomView = win->sidebarBottom ? SidebarViewToStr(win->sidebarBottom->view) : StrL("none");
    int topX = clientX(top);
    int bottomX = clientX(bottom);
    int canvasX = clientX(win->hwndCanvas);
    return finish(fmt("OK pref=%d topVis=%d bottomVis=%d topX=%d bottomX=%d canvasX=%d topView=%s bottomView=%s",
                      pref ? 1 : 0, topVis ? 1 : 0, bottomVis ? 1 : 0, topX, bottomX, canvasX, topView, bottomView),
                  0);
}

static void AppendHwndLayoutRect(str::Builder& out, MainWindow* win, Str name, HWND hwnd) {
    Rect rect;
    if (hwnd) {
        rect = hwnd == win->hwndFrame ? HwndWindowRect(hwnd) : ChildPosWithinParent(hwnd);
    }
    AppendLayoutRect(out, name, hwnd && HwndIsVisible(hwnd), rect);
}

static void AppendLayoutTree(str::Builder& out, Str path, ILayout* layout, int depth = 0) {
    if (!layout || depth > 64) {
        return;
    }
    Rect rect = layout->lastBounds;
    Kind kind = layout->GetKind();
    Str kindName = kind ? Str(kind) : StrL("none");
    out.Append(fmt("layout path=%s kind=%s visibility=%d rect=%d,%d,%d,%d\n", path, kindName,
                   (int)layout->GetVisibility(), rect.x, rect.y, rect.dx, rect.dy));
    int n = layout->LayoutChildCount();
    for (int i = 0; i < n; i++) {
        AppendLayoutTree(out, fmt("%s/%d", path, i), layout->LayoutChildAt(i), depth + 1);
    }
}

static TempStr LayoutInfoResultTemp(Str action, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->hwndFrame) {
        return finish(StrL("NOTREADY no-window\n"), 2);
    }
    MainWindow* win = gWindows[0];
    if (len(action) == 0 || str::EqI(action, StrL("get"))) {
        // report only
    } else if (str::EqI(action, StrL("start")) || str::EqI(action, StrL("reset"))) {
        gLayoutProbe.win = win;
        gLayoutProbe.count = 0;
        gLayoutProbe.active = true;
        gAfterLayout = MkFunc1Void(LayoutProbeNote);
    } else if (str::EqI(action, StrL("stop"))) {
        if (gLayoutProbe.active) {
            gAfterLayout = {};
            gLayoutProbe.active = false;
        }
    } else {
        return finish(fmt("ERROR unknown-action action=%s\n", action), 1);
    }

    bool watching = gLayoutProbe.active && gLayoutProbe.win == win;
    out.Append(fmt("OK count=%d watching=%d\n", gLayoutProbe.count, watching ? 1 : 0));
    AppendHwndLayoutRect(out, win, StrL("frame"), win->hwndFrame);
    AppendHwndLayoutRect(out, win, StrL("canvas"), win->hwndCanvas);
    AppendHwndLayoutRect(out, win, StrL("toolbar"), win->hwndToolbar);
    AppendHwndLayoutRect(out, win, StrL("tabs"), win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr);
    AppendHwndLayoutRect(out, win, StrL("menu"), win->hwndMenuReBar);
    SidebarPanel* panels[] = {win->sidebarTop, win->sidebarMiddle, win->sidebarBottom, win->favoritesTabPanel};
    Str panelNames[] = {StrL("sidebarTop"), StrL("sidebarMiddle"), StrL("sidebarBottom"), StrL("favoritesTab")};
    for (int i = 0; i < 4; i++) {
        AppendHwndLayoutRect(out, win, panelNames[i], panels[i] ? panels[i]->hwnd : nullptr);
    }
    AppendHwndLayoutRect(out, win, StrL("aiChat"), win->hwndAiChatBox);
    AppendHwndLayoutRect(out, win, StrL("captionOverlay"), win->hwndCaptionOverlay);
    // an owned popup, not a child: report it in frame client coordinates
    HWND sbV = win->overlayScrollV ? win->overlayScrollV->hwnd : nullptr;
    Rect sbRc;
    if (sbV) {
        Rect wr = HwndWindowRect(sbV);
        Point tl = HwndScreenToClient(win->hwndFrame, wr.TL());
        sbRc = {tl.x, tl.y, wr.dx, wr.dy};
    }
    AppendLayoutRect(out, StrL("overlayScrollV"), sbV && HwndIsVisible(sbV), sbRc);
    out.Append(OverlayScrollbarFindMarkersReportTemp(win->overlayScrollV));

    AppendLayoutTree(out, StrL("chrome"), win->chromeLayout);
    AppendLayoutTree(out, StrL("frameLayout"), win->frameLayout);
    AppendLayoutTree(out, StrL("caption"), win->captionLayout);
    for (int i = 0; i < 4; i++) {
        AppendLayoutTree(out, panelNames[i], panels[i] ? panels[i]->layout : nullptr);
    }
    AppendLayoutTree(out, StrL("aiChat"), win->aiChatLayout);
    AppendLayoutTree(out, StrL("homeSearch"), win->homeSearchLayout);

    DisplayModel* dm = win->AsFixed();
    if (dm) {
        if (auto* current = win->CurrentTab(); current && current->preview.image) {
            Rect r = current->preview.Bounds(dm->GetViewPort().Size());
            out.Append(fmt("epubPreview=%d,%d,%d,%d\n", r.x, r.y, r.dx, r.dy));
        }
        out.Append(fmt("pages count=%d spacing=%d,%d\n", dm->PageCount(), dm->pageSpacing.dx, dm->pageSpacing.dy));
        int n = std::min(dm->PageCount(), 8);
        for (int pageNo = 1; pageNo <= n; pageNo++) {
            PageInfo* pi = dm->GetPageInfo(pageNo);
            if (!pi) {
                continue;
            }
            Rect p = pi->pos;
            Rect s = pi->pageOnScreen;
            out.Append(fmt("page n=%d shown=%d pos=%d,%d,%d,%d screen=%d,%d,%d,%d\n", pageNo, pi->isShown ? 1 : 0, p.x,
                           p.y, p.dx, p.dy, s.x, s.y, s.dx, s.dy));
        }
    }
    return finish({}, 0);
}

// QuadPoints of markup annotations on the current document (issue #6023).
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
    WindowTab* tab = gWindows[0]->CurrentTab();
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("NOTREADY no-engine\n"), 2);
    }
    if (str::Eq(action, StrL("erase-ink"))) {
        AnnotationPlacementEraseAt(gWindows[0], Point(x, y));
    }
    if (str::Eq(action, StrL("finish-ink"))) {
        FinishInkAnnotationPlacement(gWindows[0]);
    }
    if (str::Eq(action, StrL("cancel-ink"))) {
        CancelAnnotationPlacement(gWindows[0]);
    }
    if (str::Eq(action, StrL("close-placement-hint"))) {
        CloseAnnotationPlacementHint(gWindows[0]);
    }
    // Follow a FileAttachment dest on the live page (issue #4276).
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
        gWindows[0]->ctrl->HandleLink(dest, gWindows[0]->linkHandler);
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
        Str typeName = StrL("other");
        if (tp == AnnotationType::Highlight) {
            typeName = StrL("Highlight");
        } else if (tp == AnnotationType::Underline) {
            typeName = StrL("Underline");
        } else if (tp == AnnotationType::Squiggly) {
            typeName = StrL("Squiggly");
        } else if (tp == AnnotationType::StrikeOut) {
            typeName = StrL("StrikeOut");
        } else if (tp == AnnotationType::Square) {
            typeName = StrL("Square");
        } else if (tp == AnnotationType::Circle) {
            typeName = StrL("Circle");
        } else if (tp == AnnotationType::Polygon) {
            typeName = StrL("Polygon");
        } else if (tp == AnnotationType::PolyLine) {
            typeName = StrL("PolyLine");
        } else if (tp == AnnotationType::Line) {
            typeName = StrL("Line");
        } else if (tp == AnnotationType::Ink) {
            typeName = StrL("Ink");
        } else if (tp == AnnotationType::Stamp) {
            typeName = StrL("Stamp");
        } else if (tp == AnnotationType::Redact) {
            typeName = StrL("Redact");
        } else if (tp == AnnotationType::FileAttachment) {
            typeName = StrL("FileAttachment");
        } else if (tp == AnnotationType::FreeText) {
            typeName = StrL("FreeText");
        }
        if (isRedact) {
            Vec<RectF> quads = GetQuadPointsAsRect(a);
            RectF r = GetRect(a);
            Rect screen = dm->CvtToScreen(PageNo(a), r);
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
            Rect screen = dm->CvtToScreen(PageNo(a), r);
            out.Append(fmt("type=%s page=%d rect=%g,%g,%g,%g screen=%d,%d,%d,%d\n", typeName, PageNo(a), r.x, r.y, r.dx,
                           r.dy, screen.x, screen.y, screen.dx, screen.dy));
            // A closed polyline repeats its first vertex, so a test can tell an
            // open path from one closed with Ctrl+click (issue #6119). On its
            // own line: readers of the one above anchor at its end.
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
                // extent of the stroke points, without line width
                if (len(points) > 0) {
                    PointF lo = points[0];
                    PointF hi = points[0];
                    for (PointF p : points) {
                        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
                    }
                    out.Append(fmt("inkRect=%g,%g,%g,%g\n", lo.x, lo.y, hi.x - lo.x, hi.y - lo.y));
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
            Rect screen = dm->CvtToScreen(PageNo(a), r);
            out.Append(fmt("screen=%d,%d,%d,%d\n", screen.x, screen.y, screen.dx, screen.dy));
        }
        n++;
    }
    out.Append(fmt("n=%d\n", n));
    out.Append(fmt("annotations=%d\n", len(annots)));
    {
        int textLen = 0;
        Str pageText = engine->GetTextForPage(1, &textLen);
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
    bool hasNotification = GetNotificationForGroup(gWindows[0]->hwndCanvas, kNotifAnnotation) != nullptr;
    bool selectedHover = tab->selectedAnnotation && tab->selectedAnnotation == gWindows[0]->annotationUnderCursor;
    out.Append(fmt("state selected=%d hover=%d editToolbar=%d notification=%d selectedHover=%d\n",
                   tab->selectedAnnotation ? 1 : 0, gWindows[0]->annotationUnderCursor ? 1 : 0,
                   gWindows[0]->pdfAnnotationsToolbarEnabled ? 1 : 0, hasNotification ? 1 : 0, selectedHover ? 1 : 0));
    out.Append(AnnotEditToolbarStateTemp(gWindows[0]));
    out.Append(AnnotColorPopupStateTemp());
    out.Append(AnnotFilterToolbarStateTemp(gWindows[0]));
    out.Append(AnnotationHoverOverlayStateTemp(gWindows[0]));
    out.Append(FreeTextInPlaceEditStateTemp(gWindows[0]));
    out.Append(AnnotationPlacementStateTemp(gWindows[0]));
    return finish({}, 0);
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
    } else if (type == ControlArgType::Bytes) {
        u32 n = 0;
        if (!r.ReadU32(n)) {
            DeleteControlArg(arg);
            return false;
        }
        arg->bytes = AllocArray<u8>((int)n + 1);
        arg->bytesLen = n;
        if (!r.ReadBytes(arg->bytes, n)) {
            DeleteControlArg(arg);
            return false;
        }
    } else if (type == ControlArgType::String) {
        u32 n = 0;
        if (!r.ReadU32(n)) {
            DeleteControlArg(arg);
            return false;
        }
        char* strBuf = AllocArray<char>((int)n + 1);
        if (!r.ReadBytes((u8*)strBuf, n)) {
            DeleteControlArg(arg);
            return false;
        }
        arg->str = Str(strBuf, (int)n);
        u8 zero = 1;
        if (!r.ReadBytes(&zero, 1) || zero != 0) {
            DeleteControlArg(arg);
            return false;
        }
    } else if (type == ControlArgType::List) {
        u16 count = 0;
        if (!r.ReadU16(count)) {
            DeleteControlArg(arg);
            return false;
        }
        arg->list = new Vec<ControlArg*>();
        if (!ParseArgList(r, arg->list, true, count)) {
            DeleteControlArg(arg);
            return false;
        }
    } else {
        DeleteControlArg(arg);
        return false;
    }
    *argOut = arg;
    return true;
}

static void ExecuteControlRequest(ControlRequest* req) {
    // test commands create engines, which need GDI+ and a few gSettings fields
    AutoGdiPlusShutdown gdiPlus;
    EnsureTestSettings();

    switch ((ControlCmd)req->cmd) {
        case ControlCmd::Ping:
            AppendArgString(req->results, StrL("pong"));
            AppendArgEnd(req->results);
            break;

        // Quit never waits on the "Unsaved changes" prompt: a test that wants
        // its changes kept saves them first (ResolveUnsavedChanges).
        case ControlCmd::Quit:
            DiscardUnsavedChangesInAllTabs();
            AppendArgInt(req->results, 0);
            AppendArgEnd(req->results);
            PostAppExit();
            break;

        case ControlCmd::ResolveUnsavedChanges: {
            Str action = StringArg(req, 0);
            Str path = StringArg(req, 1);
            int exitCode = 0;
            Str res = ResolveUnsavedChangesResultTemp(action, path, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageInfo: {
            int exitCode = 0;
            Str res = PageInfoResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFrameNcStrips: {
            int exitCode = 0;
            Str res = FrameNcStripsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFrameTopEdge: {
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = FrameTopEdgeResultTemp(action, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSidebarThumbnails: {
            int exitCode = 0;
            Str res = SidebarThumbnailsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestWheelWhileClosing: {
            int exitCode = 0;
            Str res = WheelWhileClosingResultTemp(&exitCode);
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

        case ControlCmd::TestRefHover: {
            // optional: "show", x, y (canvas point of a link), or
            // "showat", x, y, pageNo (page point of a link on a visible page)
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
            if (len(password) == 0 && gCli) {
                password = gCli->password;
            }
            AppendTestResult(req, 0, SearchResultTemp(pdf, needle, password));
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

        case ControlCmd::TestChm: {
            Str chm = StringArg(req, 0);
            if (len(chm) == 0) {
                AppendError(req, StrL("TestChm expects string chmPath"));
                break;
            }
            int exitCode = 0;
            Str res = ChmResultTemp(chm, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSelectionTranslate: {
            i32 backend = 0;
            Str srcLang = StringArg(req, 1);
            Str dstLang = StringArg(req, 2);
            Str text = StringArg(req, 3);
            if (!IntArg(req, 0, backend) || len(srcLang) == 0 || len(dstLang) == 0 || len(text) == 0) {
                AppendError(
                    req,
                    StrL("TestSelectionTranslate expects int backend, string srcLang, string dstLang, string text"));
                break;
            }
            int exitCode = 0;
            Str res = SelectionTranslateResultTemp(backend, srcLang, dstLang, text, &exitCode);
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
            Str res = TripleClickLineSelectResultTemp(pdf, clickWord, expectedLine, &exitCode);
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

        case ControlCmd::TestClickClearsSelection: {
            Str word = StringArg(req, 0);
            if (len(word) == 0) {
                AppendError(req, StrL("TestClickClearsSelection expects string word"));
                break;
            }
            int exitCode = 0;
            Str res = ClickClearsSelectionResultTemp(word, &exitCode);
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
            TabsCtrl* tabs = win ? win->tabsCtrl : nullptr;
            if (!tabs) {
                AppendTestResult(req, 2, StrL("NOTREADY no-tabs"));
                break;
            }
            str::Builder out;
            for (int i = 0; i < tabs->TabCount(); i++) {
                out.Append(fmt("dx=%d text=%s\n", tabs->TabDx(i), tabs->GetTab(i)->text));
                if (tabs->rowDy) {
                    Rect r = tabs->TabBounds(i);
                    Rect strip = ChildPosWithinParent(tabs->hwnd);
                    out.Append(fmt("  at x=%d y=%d dy=%d\n", strip.x + r.x, strip.y + r.y, r.dy));
                }
            }
            AppendTestResult(req, 0, ToStrTemp(out));
            break;
        }

        case ControlCmd::TestSignatureStatus: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, win ? SignatureUiStateTemp(win, StringArg(req, 0)) : TempStr{});
            break;
        }

        case ControlCmd::TestLayers: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, win ? LayersStateTemp(win, StringArg(req, 0)) : TempStr{});
            break;
        }

        case ControlCmd::TestFetchRevocation: {
            DisplayModel* dm = len(gWindows) > 0 && gWindows[0] ? gWindows[0]->AsFixed() : nullptr;
            if (dm) {
                EngineMupdfFetchRevocation(dm->GetEngine());
            }
            AppendTestResult(req, dm ? 0 : 1, StrL("done"));
            break;
        }

        case ControlCmd::TestEutlUpdate: {
            Str err;
            bool ok = EutlUpdate(&err);
            AppendTestResult(req, ok ? 0 : 1, ok ? EutlCacheInfoTemp() : str::DupTemp(err));
            str::Free(err);
            break;
        }

        case ControlCmd::TestDrawRectSelection: {
            int exitCode = 0;
            Str res = DrawRectSelectionResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRectSelectionDrag: {
            Str word = StringArg(req, 0);
            if (len(word) == 0) {
                AppendError(req, StrL("TestRectSelectionDrag expects string word"));
                break;
            }
            int exitCode = 0;
            Str res = RectSelectionDragResultTemp(word, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindResultsOrder: {
            Str term = StringArg(req, 0);
            if (len(term) == 0) {
                AppendError(req, StrL("TestFindResultsOrder expects string term, int startPage"));
                break;
            }
            i32 startPage = 0;
            IntArg(req, 1, startPage);
            int exitCode = 0;
            Str res = FindResultsOrderResultTemp(term, startPage, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindResultPageColumnClip: {
            int exitCode = 0;
            Str res = FindResultPageColumnClipResultTemp(&exitCode);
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
                AppendError(
                    req, StrL("TestSignDocument expects string pdfPath, string destPath [, thumbprint] [, certPath] [, "
                              "password] [, imagePath] [, appearanceFlags] [, certifyLevel] [, lockFlags]"));
                break;
            }
            int exitCode = 0;
            Str res = SignDocumentResultTemp(pdfPath, destPath, thumbprint, certPath, certPassword, imagePath,
                                             appearanceFlags, certifyLevel, lockFlags, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        // What InitializePolicies actually granted. Used by the restrict.ini
        // GHSA test so it does not have to detect an IFileOpenDialog window
        // (that dialog is often hosted out-of-process and misses a 3s poll).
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

        case ControlCmd::TestCadEnhanceColors: {
            Str path = StringArg(req, 0);
            i32 pageNo = 1;
            i32 zoomPercent = 25;
            if (len(path) == 0 || !IntArg(req, 1, pageNo)) {
                AppendError(req, StrL("TestCadEnhanceColors expects string path, int pageNo [, int zoomPercent]"));
                break;
            }
            IntArg(req, 2, zoomPercent); // optional
            int exitCode = 0;
            Str res = CadEnhanceColorsResultTemp(path, pageNo, zoomPercent, &exitCode);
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

        case ControlCmd::TestWindowStateDuringLoad: {
            int exitCode = 0;
            Str res = WindowStateDuringLoadResultTemp(&exitCode);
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

        case ControlCmd::TestDestZoomNav: {
            i32 destNo = 1;
            i32 startZoomPerc = 0;
            if (!IntArg(req, 0, destNo)) {
                AppendError(req, StrL("TestDestZoomNav expects int destNo (1-based) [, int startZoomPerc]"));
                break;
            }
            IntArg(req, 1, startZoomPerc); // optional
            int exitCode = 0;
            Str res = DestZoomNavResultTemp(destNo, startZoomPerc, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAnnotEditorLayout: {
            int exitCode = 0;
            Str res = AnnotEditorLayoutResultTemp(&exitCode);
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
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = DisplayModeResultTemp(action, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDocumentSignatures: {
            int exitCode = 0;
            Str res = DocumentSignaturesResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCommandPalette: {
            int exitCode = 0;
            Str res = CommandPaletteStateTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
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

        case ControlCmd::TestDocumentFontList: {
            int exitCode = 0;
            Str res = DocumentFontListResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDocumentProperties: {
            int exitCode = 0;
            Str action = StringArg(req, 0);
            Str res;
            if (str::Eq(action, StrL("buttons"))) {
                res = PropertiesDialogButtonsTemp(&exitCode);
            } else if (str::Eq(action, StrL("update-eutl"))) {
                res = PropertiesDialogClickUpdateEutlTemp(&exitCode);
            } else if (str::Eq(action, StrL("cancel-eutl"))) {
                res = PropertiesDialogClickCancelEutlTemp(&exitCode);
            } else {
                res = DocumentPropertiesResultTemp(&exitCode);
            }
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindPageRange: {
            Str pdf = StringArg(req, 0);
            Str needle = StringArg(req, 1);
            i32 first = 0;
            i32 last = 0;
            IntArg(req, 2, first);
            IntArg(req, 3, last);
            Str spec = StringArg(req, 4); // optional "3,4-6,18-"
            if (len(pdf) == 0 || len(needle) == 0) {
                AppendError(
                    req,
                    StrL(
                        "TestFindPageRange expects string pdf, string needle [, int first, int last [, string spec]]"));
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

        case ControlCmd::TestSidebarLayout: {
            int exitCode = 0;
            Str res = SidebarLayoutResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestLayout: {
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = LayoutInfoResultTemp(action, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestDpi: {
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = DpiResultTemp(action, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindUiState: {
            Str action = StringArg(req, 0);
            int exitCode = 0;
            Str res = FindUiStateResultTemp(action, &exitCode);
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

        case ControlCmd::TestReadAloudPlaybackBar: {
            int exitCode = 0;
            Str res = ReadAloudPlaybackBarStateTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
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

        case ControlCmd::TestSelectionVars: {
            Str pattern = StringArg(req, 0);
            int exitCode = 0;
            Str res = SelectionVarsResultTemp(pattern, &exitCode);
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

        case ControlCmd::TestMarkupAnnots: {
            Str action = StringArg(req, 0);
            i32 x = 0;
            i32 y = 0;
            if (action && (!IntArg(req, 1, x) || !IntArg(req, 2, y))) {
                AppendError(req, StrL("TestMarkupAnnots expects action, x, y"));
                break;
            }
            int exitCode = 0;
            Str res = MarkupAnnotsResultTemp(action, x, y, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFindWindowContents: {
            int exitCode = 0;
            Str res = FindWindowContentsResultTemp(&exitCode);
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

        case ControlCmd::TestTemporaryFile: {
            int exitCode = 0;
            Str res = TemporaryFileResultTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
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

        case ControlCmd::TestSidebarCursor: {
            i32 x = 0;
            i32 y = 0;
            if (!IntArg(req, 0, x) || !IntArg(req, 1, y)) {
                AppendError(req, StrL("TestSidebarCursor expects int x, int y"));
                break;
            }
            SetSidebarTestCursor(Point(x, y));
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestMarkdownServed: {
            int exitCode = 0;
            Str res = MarkdownServedResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestLinkDestHighlight: {
            int exitCode = 0;
            Str res = LinkDestHighlightResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestConvertToImages: {
            Str templatePath = StringArg(req, 0);
            Str pagesSpec = StringArg(req, 1);
            if (len(templatePath) == 0 || len(pagesSpec) == 0) {
                AppendError(req, StrL("TestConvertToImages expects string templatePath, string pages"));
                break;
            }
            // optional; 0 means the dialog's default
            i32 dpi = 0;
            IntArg(req, 2, dpi);
            int exitCode = 0;
            Str res = ConvertPagesToImagesResultTemp(templatePath, pagesSpec, dpi, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestSaveSelectionAsImage: {
            Str destPath = StringArg(req, 0);
            i32 dpi = 0;
            i32 pageNo = 0;
            i32 x = 0;
            i32 y = 0;
            i32 dx = 0;
            i32 dy = 0;
            if (len(destPath) == 0 || !IntArg(req, 1, dpi) || !IntArg(req, 2, pageNo) || !IntArg(req, 3, x) ||
                !IntArg(req, 4, y) || !IntArg(req, 5, dx) || !IntArg(req, 6, dy)) {
                AppendError(req, StrL("TestSaveSelectionAsImage expects path, dpi, page, x, y, dx, dy"));
                break;
            }
            int exitCode = 0;
            Str res = SaveSelectionAsImageResultTemp(destPath, dpi, pageNo, x, y, dx, dy, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestConvertToPdf: {
            Str srcPath = StringArg(req, 0);
            Str destPath = StringArg(req, 1);
            if (len(srcPath) == 0 || len(destPath) == 0) {
                AppendError(req, StrL("TestConvertToPdf expects string srcPath, string destPath"));
                break;
            }
            int exitCode = 0;
            Str res = ConvertImageCollectionToPdfResultTemp(srcPath, destPath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestInvokeCommand: {
            Str name = StringArg(req, 0);
            if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->hwndFrame) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            MainWindow* win = gWindows[0];
            if (str::EqI(name, StrL("WM_CLOSE"))) {
                PostMessageW(win->hwndFrame, WM_CLOSE, 0, 0);
                AppendTestResult(req, 0, StrL("OK"));
                break;
            }
            int cmdId = GetCommandIdByName(name);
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
            LPARAM lp = 0;
            if (IntArg(req, 1, x) && IntArg(req, 2, y)) {
                lp = MAKELPARAM((WORD)x, (WORD)y);
            }
            HwndPostCommand(win->hwndFrame, cmdId, lp);
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestSelectTab: {
            if (len(gWindows) == 0 || !gWindows[0]) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            MainWindow* win = gWindows[0];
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
            int curr = win->tabsCtrl ? win->tabsCtrl->GetSelected() : -1;
            AppendTestResult(req, 0, fmt("idx=%d count=%d", curr, nTabs));
            break;
        }

        case ControlCmd::TestCurrentTab: {
            if (len(gWindows) == 0 || !gWindows[0]) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            WindowTab* tab = gWindows[0]->CurrentTab();
            if (!tab || len(tab->filePath) == 0) {
                AppendTestResult(req, 2, StrL("NOTREADY no-tab"));
                break;
            }
            int page = tab->ctrl ? tab->ctrl->CurrentPageNo() : 0;
            TempStr res = fmt("path=%s page=%d", tab->filePath, page);
            if (tab->loadCopyBytesCopied >= 0) {
                res = fmt("%s copied=%d/%d", res, tab->loadCopyBytesCopied, tab->loadCopyBytesTotal);
            }
            TempStr loadingMsg = tab->loadState == WindowTab::LoadState::Loading ? LoadingMessageTemp(tab)
                                                                                 : FolderLoadingMessageTemp(tab);
            if (loadingMsg) {
                res = fmt("%s msg=%s", res, loadingMsg);
            }
            AppendTestResult(req, 0, res);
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

        case ControlCmd::TestOpenFileNames: {
#if OS_WIN
            SetTestOpenFileNames(StringArg(req, 0));
#endif
            AppendTestResult(req, 0, StrL("OK"));
            break;
        }

        case ControlCmd::TestTabGroups: {
            int exitCode = 0;
            Str res = TabGroupsTestTemp(StringArg(req, 0), &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAIChatSessions: {
            int exitCode = 0;
            Str res = AIChatSessionsTestTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestFailSavePrompt: {
            gTestFailSavePrompt = true;
            AppendTestResult(req, 0, StrL("OK"));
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
            SetTestSaveFileName(StringArg(req, 0));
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

        case ControlCmd::TestPdfScript: {
            i32 idx = -1;
            IntArg(req, 1, idx);
            int exitCode = 0;
            Str res = PDFScriptTestTemp(StringArg(req, 0), idx, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestPageAdjust: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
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

        case ControlCmd::TestVirtTree: {
            str::Builder out;
            AppendVirtTreeDump(out, StringArg(req, 0));
            AppendTestResult(req, 0, ToStrTemp(out));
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

        case ControlCmd::TestImageOrientation: {
            Str pdfPath = StringArg(req, 0);
            i32 pageNo = 0;
            if (len(pdfPath) == 0 || !IntArg(req, 1, pageNo) || pageNo < 1) {
                AppendError(req, StrL("TestImageOrientation expects string pdfPath, int pageNo"));
                break;
            }
            Str bmpPath = StringArg(req, 2); // optional
            int exitCode = 0;
            Str res = ImageOrientationResultTemp(pdfPath, pageNo, bmpPath, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestCommandVisibility: {
            Str name = StringArg(req, 0);
            int cmdId = GetCommandIdByName(name);
            if (cmdId <= 0) {
                AppendError(req, StrL("TestCommandVisibility expects a command name"));
                break;
            }
            if (len(gWindows) == 0 || !gWindows[0]) {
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
                pt = Point{x, y};
            }
            AppCommandCtx ctx = NewAppCommandCtx(gWindows[0], pt);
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

        case ControlCmd::TestExtractPages: {
            Str destPath = StringArg(req, 0);
            Str pagesSpec = StringArg(req, 1);
            i32 annotsOnly = 0;
            IntArg(req, 2, annotsOnly);
            if (len(destPath) == 0 || len(pagesSpec) == 0) {
                AppendError(req, StrL("TestExtractPages expects string dest, string pages [, int annotsOnly]"));
                break;
            }
            int exitCode = 0;
            Str res = ExtractPdfPagesResultTemp(destPath, pagesSpec, annotsOnly, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAnnotFilter: {
            if (len(gWindows) == 0 || !gWindows[0]) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            MainWindow* win = gWindows[0];
            Str action = StringArg(req, 0);
            if (str::EqI(action, StrL("set"))) {
                ApplyAnnotFilterText(win, StringArg(req, 1));
            } else if (str::EqI(action, StrL("paint"))) {
                PaintAnnotFilterWindow(win);
            } else if (str::EqI(action, StrL("note"))) {
                ToggleAnnotFilterNote(win);
            } else if (str::EqI(action, StrL("expand"))) {
                ToggleAnnotFilterExpanded(win);
            } else if (str::EqI(action, StrL("follow"))) {
                ToggleAnnotFilterFollow(win);
            } else if (str::EqI(action, StrL("editfield"))) {
                i32 field = 0;
                IntArg(req, 1, field);
                AnnotFilterStartFieldEdit(win, field);
            }
            AppendTestResult(req, 0, AnnotFilterToolbarStateTemp(win));
            break;
        }

        case ControlCmd::CrashMe:
            log(StrL("ControlCmd::CrashMe\n"));
            CrashMe();
            break;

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
            AppendTestResult(req, 0, StrL("OK"));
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
                MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
                AppendTestResult(req, 0, PageGridProbeTemp(win ? win->AsFixed() : nullptr));
                break;
            } else if (str::EqI(action, StrL("drag-grid"))) {
                Str phase = StringArg(req, 1);
                i32 x = 0;
                i32 y = 0;
                bool hasPt = IntArg(req, 2, x) && IntArg(req, 3, y);
                MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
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
            }
            AppendTestResult(req, 0, PageGridStateTemp());
            break;
        }

        case ControlCmd::TestImageReplace: {
            i32 pageNo = 0, imageIdx = 0;
            IntArg(req, 1, pageNo);
            IntArg(req, 2, imageIdx);
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            AppendTestResult(req, 0, TestImageReplace(win, StringArg(req, 0), pageNo, imageIdx, StringArg(req, 3)));
            break;
        }

        case ControlCmd::TestMeasurement: {
            i32 pageNo = 0, x = 0, y = 0;
            IntArg(req, 1, pageNo);
            IntArg(req, 2, x);
            IntArg(req, 3, y);
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            Str res = TestMeasurement(win, StringArg(req, 0), pageNo, PointF((float)x, (float)y), StringArg(req, 1),
                                      StringArg(req, 2));
            AppendTestResult(req, 0, res);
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

        case ControlCmd::TestFindHistory: {
            int exitCode = 0;
            Str res = FindHistoryResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestHomeSelection: {
            Str mode = StringArg(req, 0);
            if (mode) {
                SetHomePageListView(str::EqI(mode, StrL("list")));
                if (len(gWindows) > 0) {
                    MainWindow* win = gWindows[0];
                    if (win && win->IsCurrentTabAbout()) {
                        HomePageInvalidateLayoutCache();
                        win->RedrawAll(true);
                    }
                }
            }
            int exitCode = 0;
            Str res = HomeSelectionResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestContextMenuAt: {
            MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
            if (!win) {
                AppendTestResult(req, 2, StrL("NOTREADY no-window"));
                break;
            }
            Str name = StringArg(req, 2);
            int invoke = name ? GetCommandIdByName(name) : 0;
            AppendTestResult(req, 0, HomeContextMenuRowsTemp(win, invoke));
            break;
        }

        case ControlCmd::TestHomeListRows: {
            int exitCode = 0;
            Str res = HomeListRowsResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAdvSettingsRows: {
            Str action = StringArg(req, 0);
            i32 arg = 0;
            IntArg(req, 1, arg); // optional; only "scroll" uses it
            if (len(action) == 0) {
                AppendError(req, StrL("TestAdvSettingsRows expects string action [, int rows]"));
                break;
            }
            int exitCode = 0;
            Str res = AdvSettingsRowsResultTemp(action, arg, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestScrollState: {
            if (str::Eq(StringArg(req, 0), StrL("touchpad"))) {
                i32 dx = 0, dy = 0;
                MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
                DisplayModel* dm = win ? win->AsFixed() : nullptr;
                if (!dm || !IntArg(req, 1, dx) || !IntArg(req, 2, dy)) {
                    AppendError(req, StrL("touchpad expects a fixed-page document and two pixel deltas"));
                    break;
                }
                Rect before = dm->GetViewPort();
                ScrollCanvasFromTouchpad(win, Point(dx, dy));
                Rect after = dm->GetViewPort();
                AppendTestResult(req, 0, fmt("OK dx=%d dy=%d", after.x - before.x, after.y - before.y));
                break;
            }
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
            Str action = StringArg(req, 0);
            i32 pageNo = 0;
            IntArg(req, 1, pageNo); // optional for next/prev/page
            if (len(action) == 0) {
                AppendError(req, StrL("TestFavoriteNav expects string action [, int pageNo]"));
                break;
            }
            int exitCode = 0;
            Str res = FavoriteNavResultTemp(action, pageNo, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestToolbarButtons: {
            int exitCode = 0;
            Str res = ToolbarButtonsResultTemp(&exitCode);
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
            int exitCode = 0;
            Str res = SelectTextKeyboardResultTemp(&exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAIChat: {
            i32 backend = 0;
            Str filePath = StringArg(req, 1);
            Str message = StringArg(req, 2);
            if (!IntArg(req, 0, backend) || len(filePath) == 0 || len(message) == 0) {
                AppendError(req, StrL("TestAIChat expects int backend, string filePath, string message"));
                break;
            }
            int exitCode = 0;
            Str res = AIChatTestResultTemp(backend, filePath, message, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestAIChatReplay: {
            Str userMsg = StringArg(req, 0);
            Str response = StringArg(req, 1);
            Str action = StringArg(req, 2);
            if (gForTesting && len(action) && !str::Eq(action, StrL("citation"))) {
                MainWindow* win = len(gWindows) ? gWindows[0] : nullptr;
                if (!win || !win->aiChatWebViewReady || !win->aiChatWebView) {
                    AppendTestResult(req, 2, StrL("Waiting for chat"));
                    break;
                }
                if (str::Eq(action, StrL("dom"))) {
                    // WebView2 delivers the snapshot asynchronously. Poll on the next request.
                    static str::Builder snapshot;
                    if (len(snapshot)) {
                        AppendTestResult(req, 0, str::DupTemp(ToStr(snapshot)));
                        snapshot.Reset();
                        break;
                    }
                    auto* view = win->aiChatWebView;
                    view->events.jsNotify = [](void*, Str method, Str params) {
                        if (str::Eq(method, StrL("chatDOM"))) {
                            snapshot.Reset();
                            snapshot.Append(params);
                        }
                    };
                    view->Eval(
                        StrL("window.__sumatra__.notify('chatDOM', "
                             "document.querySelector('#chat .assistant:last-child')?.innerHTML || '', "
                             "!!document.querySelector('link[href=\"temml.css\"]')?.sheet)"));
                    AppendTestResult(req, 2, StrL("Waiting for snapshot"));
                    break;
                }
                if (str::Eq(action, StrL("stream")) || str::Eq(action, StrL("finish"))) {
                    if (len(userMsg)) {
                        WebViewAddUser(win, userMsg);
                    }
                    WebViewAppendText(win, response);
                    if (str::Eq(action, StrL("finish"))) {
                        WebViewFlushBlock(win);
                    }
                    AppendTestResult(req, 0, StrL("OK"));
                    break;
                }
            }
            if (len(userMsg) == 0 || len(response) == 0) {
                AppendError(req, StrL("TestAIChatReplay expects string userMsg, string response"));
                break;
            }
            int exitCode = 0;
            Str res = AIChatTestReplayResultTemp(userMsg, response, action, &exitCode);
            AppendTestResult(req, exitCode, res);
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

        case ControlCmd::TestSelectionSurvivesRenumber: {
            i32 layoutChapter = 2;
            IntArg(req, 0, layoutChapter); // optional
            int exitCode = 0;
            Str res = RenumberSelResultTemp(layoutChapter, &exitCode);
            AppendTestResult(req, exitCode, res);
            break;
        }

        case ControlCmd::TestRenderSelections: {
            int exitCode = 0;
            Str res = RenderSelectionsResultTemp(&exitCode);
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

        case ControlCmd::StopPerfLog:
            StopPerfLog();
            AppendTestResult(req, 0, StrL("OK"));
            break;

        default:
            AppendError(req, StrL("unknown control command"));
            break;
    }
    req->done.Set();
}

// Snapshot for WaitRenderIdle. Must run on the UI thread: window/doc state
// and the cache walk both belong there. Does not block; the control thread
// polls so WM_PAINT can still request missing tiles.
void SnapshotRenderIdle(ControlRequest* req) {
    req->idleState = RenderIdleState::NotReady;
    req->idleInfo[0] = 0;
    if (gIsStartup) {
        // LoadOnStartup applies -zoom after the first paint; a snapshot
        // during that window would see the default-zoom tiles as "done"
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("startup"));
        req->done.Set();
        return;
    }
    if (len(gWindows) == 0) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("no-window"));
        req->done.Set();
        return;
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("no-doc"));
        req->done.Set();
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        // ebook / CHM / etc.: nothing in RenderCache to wait for
        req->idleState = RenderIdleState::Idle;
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("no-fixed"));
        req->done.Set();
        return;
    }
    // Paint first: that's what queues missing target tiles. Checking the
    // cache before this paint sees a leftover preview and no in-flight work.
    // DrainQueue runs RenderFinished from tiles that completed during the
    // paint; that posts another repaint which may request the next resolution.
    if (win->hwndCanvas) {
        InvalidateRect(win->hwndCanvas, nullptr, FALSE);
        UpdateWindow(win->hwndCanvas);
    }
    uitask::DrainQueue();
    // a drained task can swap the document (ReloadDocumentAsyncFinish) or
    // close the window, which frees the DisplayModel taken above
    win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("doc-changed"));
        req->done.Set();
        return;
    }
    if (win->hwndCanvas) {
        InvalidateRect(win->hwndCanvas, nullptr, FALSE);
        UpdateWindow(win->hwndCanvas);
    }
    float zoomV = dm->GetZoomVirtual(true);
    int pageNo = dm->FirstVisiblePageNo();
    if (pageNo < 1) {
        pageNo = 1;
    }
    float zoomR = dm->GetZoomReal(pageNo);
    USHORT res = gRenderCache ? gRenderCache->GetTileRes(dm, pageNo) : (USHORT)0;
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
    int nQ = gRenderCache ? gRenderCache->requestCount : -1;
    TempStr busyInfo = gRenderCache ? gRenderCache->BusyInfoTemp(dm) : (TempStr) "";
    str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)),
                fmt("zoomV=%.1f zoomR=%.3f res=%d vp=%dx%d ready=%d q=%d why=%s %s", zoomV, zoomR, (int)res, vp.dx,
                    vp.dy, ready ? 1 : 0, nQ, whyNot, busyInfo));
    req->idleState = ready ? RenderIdleState::Idle : (gRenderCache ? RenderIdleState::Busy : RenderIdleState::NotReady);
    req->done.Set();
}

void SnapshotSessionRestore(ControlRequest* req) {
    req->idleState = RenderIdleState::NotReady;
    req->idleInfo[0] = 0;
    if (!IsSessionRestoreFinished() || gIsStartup) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("startup"));
        req->done.Set();
        return;
    }
    if (HasPendingDocumentLoads()) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("loading"));
        req->done.Set();
        return;
    }
    if (len(gWindows) > 0 && gWindows[0] && gWindows[0]->uiState.updatePending) {
        str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("ui-pending"));
        req->done.Set();
        return;
    }
    req->idleState = RenderIdleState::Idle;
    str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), StrL("restored"));
    req->done.Set();
}

// Snapshot for WaitHomePainted: the home page has been painted at least once
// after startup finished.
static void SnapshotHomePainted(ControlRequest* req) {
    req->idleState = RenderIdleState::NotReady;
    int n = gHomePagePaintCount;
    Str why = gIsStartup ? StrL("startup") : (n == 0 ? StrL("not-painted") : StrL("painted"));
    if (!gIsStartup && n > 0) {
        req->idleState = RenderIdleState::Idle;
    }
    str::BufSet(Str(req->idleInfo, dimof(req->idleInfo)), fmt("%s n=%d", why, n));
    req->done.Set();
}

// Block on the control thread until the home page's first paint. Optional
// first int arg is the timeout.
static void RunWaitHomePainted(ControlRequest* req) {
    i32 timeoutMs = 15000;
    IntArg(req, 0, timeoutMs);
    u64 start = GetTickCount64();
    u64 deadline = start + (u64)std::max(timeoutMs, 1);
    for (;;) {
        req->done.Reset();
        uitask::Post(MkFunc0<ControlRequest>(SnapshotHomePainted, req), "WaitHomePainted");
        req->done.Wait();
        if (req->idleState == RenderIdleState::Idle) {
            AppendTestResult(req, 0, Str(req->idleInfo));
            return;
        }
        if (GetTickCount64() >= deadline) {
            AppendTestResult(req, 1, fmt("timeout %s", Str(req->idleInfo)));
            return;
        }
        ControlPollSleep(start);
    }
}

static void RunControlOnUi(ControlRequest* req) {
    if ((ControlCmd)req->cmd == ControlCmd::WaitHomePainted) {
        RunWaitHomePainted(req);
        return;
    }
    uitask::Post(MkFunc0<ControlRequest>(ExecuteControlRequest, req), "SumatraControl");
    req->done.Wait();
}

// returns true if the app is quitting, so the listener thread should exit
// instead of blocking in ConnectNamedPipe (ASan shutdown hangs on that).
// A failed write of Quit still counts as quitting.
bool ProcessControlConnection(HANDLE h) {
    for (;;) {
        ControlServeResult step = ServeControlRequest(h, RunControlOnUi);
        if (!step.hadRequest) {
            return false;
        }
        if (!step.wrote || step.isQuit) {
            return step.isQuit;
        }
    }
}

void StartSumatraControl(Str pipeName) {
    if (len(pipeName) == 0) {
        return;
    }
    auto* arg = new ControlThreadArg{str::Dup(pipeName)};
    RunAsync(MkFunc0(SumatraControlThread, arg), StrL("SumatraControl"));
}
