/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's AnnotTextPopup.cpp - the read-only card with an annotation's whole
// text, opened by clicking it outside Edit PDF mode. orig hosts a borderless
// multi-line edit in a layered popup window; here the card is an absolutely
// positioned gpui element in the canvas with the same header (author on the
// left, date on the right, a rule under them) and the same colors.

#include "gui/GpuiBridge.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "Annotation.h"
#include "PdfDate.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "Translations.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "AnnotTextPopup.h"
#include "AppHelpersCommon.h"
#include "AnnotTextPopupCommon.h"
#include "Commands.h"
#include "Toolbar.h"

// from AnnotEditToolbarCommon.h, whose kMargin / kCornerRadius clash with this
// card's (AnnotTextPopupCommon.h)
Color PdfToWinColor(PdfColor c);

// a recolor swatch on a text markup's card
constexpr int kSwatchSize = 14;

// text size when PopupFontSize is unset, and the average char width it gives
constexpr int kDefaultTextPx = 13;
constexpr int kDefaultCharDx = 8;

struct AnnotTextPopup {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    Annotation* annot = nullptr;
    Str author; // owned
    Str date;   // owned
    Str text;   // owned
    gp::Bounds measured;
    // shown by hovering (hides when the pointer leaves), not by a click
    bool fromHover = false;
    bool overCard = false;
    // the markup's color, read when shown: reading it takes the document lock
    PdfColor color = 0;

    ~AnnotTextPopup() {
        str::Free(author);
        str::Free(date);
        str::Free(text);
    }
};

bool IsAnnotationTextPopupShown(MainWindow* win) {
    AnnotTextPopup* p = win ? win->annotTextPopup : nullptr;
    return p && p->annot != nullptr;
}

bool IsAnnotationTextPopupShownFor(MainWindow* win, Annotation* annot) {
    AnnotTextPopup* p = win ? win->annotTextPopup : nullptr;
    return p && annot && p->annot == annot;
}

void HideAnnotationTextPopup(MainWindow* win) {
    AnnotTextPopup* p = win ? win->annotTextPopup : nullptr;
    if (!p || !p->annot) {
        return;
    }
    p->annot = nullptr;
    p->tab = nullptr;
    p->fromHover = false;
    p->overCard = false;
    AppShellInvalidate(win);
}

void DeleteAnnotationTextPopup(MainWindow* win) {
    AnnotTextPopup* p = win ? win->annotTextPopup : nullptr;
    if (!p) {
        return;
    }
    win->annotTextPopup = nullptr;
    delete p;
    DeleteCommentHover(win);
}

bool IsAnnotationTextPopupFromHover(MainWindow* win) {
    return IsAnnotationTextPopupShown(win) && win->annotTextPopup->fromHover;
}

bool IsMouseOverAnnotationTextPopup(MainWindow* win) {
    return IsAnnotationTextPopupShown(win) && win->annotTextPopup->overCard;
}

Annotation* AnnotationTextPopupAnnot(MainWindow* win) {
    return IsAnnotationTextPopupShown(win) ? win->annotTextPopup->annot : nullptr;
}

void AnnotTextPopupColorChanged(MainWindow* win) {
    Annotation* annot = AnnotationTextPopupAnnot(win);
    if (annot) {
        win->annotTextPopup->color = GetColor(annot);
        AppShellInvalidate(win);
    }
}

// ng: the shell's tick drives the hover every frame
void CommentHoverArmTimer(MainWindow*) {}

bool ShowAnnotationTextPopup(MainWindow* win, Annotation* annot) {
    if (!win || !win->AsFixed() || !AnnotationHasText(annot)) {
        return false;
    }
    if (!win->annotTextPopup) {
        auto* p = new AnnotTextPopup();
        p->win = win;
        win->annotTextPopup = p;
    }
    AnnotTextPopup* p = win->annotTextPopup;
    p->annot = annot;
    p->tab = win->CurrentTab();
    p->fromHover = false;
    p->overCard = false;
    // the last card's size would place this one
    p->measured = {};
    // who wrote the comment; the annotation's type name when it has no author, so
    // the header never comes up empty (orig's PopupAuthorTemp)
    Str author = Author(annot);
    if (len(author) == 0) {
        author = AnnotationReadableNameTemp(Type(annot));
    }
    str::ReplaceWithCopy(&p->author, author);
    str::ReplaceWithCopy(&p->date, FormatPdfDateLocalTimeTemp(ModificationDate(annot)));
    str::ReplaceWithCopy(&p->text, Contents(annot));
    p->color = GetColor(annot);
    AppShellInvalidate(win);
    return true;
}

bool ShowAnnotationTextPopupFromHover(MainWindow* win, Annotation* annot) {
    if (!ShowAnnotationTextPopup(win, annot)) {
        return false;
    }
    win->annotTextPopup->fromHover = true;
    return true;
}

struct AnnotTextPopupView {
    MainWindow* win = nullptr;

    static void OnClose(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnEdit(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnHover(AnnotTextPopupView* self, gp::Ctx* cx, const gp::HoverEvent* ev);
    static void OnSwatch(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
};

static gp::Entity<AnnotTextPopupView> gAnnotTextPopupView;

void AnnotTextPopupView::OnClose(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    Annotation* annot = AnnotationTextPopupAnnot(self->win);
    HideAnnotationTextPopup(self->win);
    CommentHoverDismissed(self->win, annot);
    gp::Notify(cx);
}

void AnnotTextPopupView::OnEdit(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    AnnotTextPopupEdit(self->win);
    gp::Notify(cx);
}

void AnnotTextPopupView::OnSwatch(AnnotTextPopupView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    AnnotTextPopupSetColor(self->win, (int)idx);
    gp::Notify(cx);
}

// a hover card stays while the pointer is on it
void AnnotTextPopupView::OnHover(AnnotTextPopupView* self, gp::Ctx*, const gp::HoverEvent* ev) {
    AnnotTextPopup* p = self->win ? self->win->annotTextPopup : nullptr;
    if (p && p->annot) {
        p->overCard = ev->hovered;
    }
}

gp::El* AnnotTextPopupBuild(MainWindow* win, gp::Ctx* cx) {
    AnnotTextPopup* p = win ? win->annotTextPopup : nullptr;
    if (!p || !p->annot) {
        return nullptr;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !IsCurrentTab(win, p->tab) || !AnnotationIsLive(p->annot) || !dm->PageVisible(PageNo(p->annot))) {
        HideAnnotationTextPopup(win);
        return nullptr;
    }
    if (!gAnnotTextPopupView.IsValid()) {
        gAnnotTextPopupView = gp::EntityNewState<AnnotTextPopupView>(cx->app);
    }
    auto* view = (AnnotTextPopupView*)gp::EntityGet(cx->app, gAnnotTextPopupView.id);
    view->win = win;

    Color bg = PopupBg();
    Color fg = PopupText();
    float margin = (float)DpiScale(kMargin);
    // Annotations.PopupFontSize sizes the text; the header stays a px smaller
    int textPx = GetAnnotPopupFontSize();
    textPx = textPx > 0 ? textPx : kDefaultTextPx;
    int headerPx = textPx - 1;
    int charDx = kDefaultCharDx * textPx / kDefaultTextPx;
    float maxW = (float)std::max(DpiScale(kMinWidth), std::min(win->canvasRc.dx - 32, kMaxLineChars * charDx));
    float maxH = (float)(win->canvasRc.dy * kMaxHeightPercent / 100);

    gp::El* card = gp::Div(cx->a)
                       ->FlexCol()
                       ->Gap(4)
                       ->Pad(margin)
                       ->MaxW(maxW)
                       ->MaxH(maxH)
                       ->Radius((float)DpiScale(kCornerRadius))
                       ->Bg(ToGpui(bg))
                       ->Border(1, ToGpui(ThemeEdgeColor()))
                       ->OnHover(gp::ListenTo(gAnnotTextPopupView, &AnnotTextPopupView::OnHover));
    // author on the left, date on the right, with a rule underneath
    gp::El* header = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(12)->W(gp::kFill);
    Str author = p->author;
    header->Child(
        gp::TextEl(cx->a, GpuiDup(cx->a, author))->Font((float)headerPx)->Bold()->Fg(ToGpui(fg))->Flex1()->Truncate());
    if (len(p->date) > 0) {
        header->Child(gp::TextEl(cx->a, GpuiDup(cx->a, p->date))->Font((float)headerPx)->Fg(ToGpui(PopupMutedText())));
    }
    header->Child(gpc::Button::New(cx, GStrL("annot-popup-close"))
                      ->Icon(gp::IconName::Close)
                      ->Ghost()
                      ->Compact()
                      ->WithSize(gp::UiSize::XSmall)
                      ->Tooltip(ToGpui(Tr("Close")))
                      ->OnClick(gp::ListenTo(gAnnotTextPopupView, &AnnotTextPopupView::OnClose))
                      ->IntoEl());
    card->Child(header);
    card->Child(gp::Div(cx->a)->W(gp::kFill)->H(1)->MarginB((float)DpiScale(kRuleGap))->Bg(ToGpui(PopupRuleColor())));
    card->Child(gp::TextEl(cx->a, GpuiDup(cx->a, p->text))->Font((float)textPx)->Fg(ToGpui(fg))->Wrap()->W(gp::kFill));

    // the preset colors for text markup, its own ringed, then Edit
    gp::El* actions = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(4)->MarginT(4)->W(gp::kFill);
    if (AnnotTextPopupHasSwatches(win)) {
        Vec<Color> swatches;
        AnnotPresetColors(CmdCreateAnnotHighlight, swatches);
        PdfColor pc = p->color;
        bool hasColor = pc != 0 && pc != (PdfColor)kColorUnset;
        Color current = PdfToWinColor(pc);
        float d = (float)DpiScale(kSwatchSize);
        for (int i = 0; i < len(swatches); i++) {
            Color c = swatches[i] & 0xffffff;
            bool on = hasColor && c == (current & 0xffffff);
            actions->Child(
                gp::Div(cx->a)
                    ->W(d)
                    ->H(d)
                    ->Shrink0()
                    ->Radius(d / 2)
                    ->Bg(ToGpui(c))
                    ->Border(on ? 2.f : 1.f, ToGpui(on ? fg : ThemeEdgeColor()))
                    ->Cursor(gp::CursorKind::Pointer)
                    ->PathClick(GpuiDup(cx->a, fmt("annot-popup-col-%d", i)))
                    ->OnClick(gp::ListenTo(gAnnotTextPopupView, &AnnotTextPopupView::OnSwatch, (intptr_t)i)));
        }
    }
    actions->Child(gp::Div(cx->a)->Flex1());
    actions->Child(gpc::Button::New(cx, GStrL("annot-popup-edit"))
                       ->Label(ToGpui(Tr("Edit")))
                       ->Ghost()
                       ->Compact()
                       ->WithSize(gp::UiSize::XSmall)
                       ->Tooltip(ToGpui(Tr("Edit the comment")))
                       ->OnClick(gp::ListenTo(gAnnotTextPopupView, &AnnotTextPopupView::OnEdit))
                       ->IntoEl()
                       ->Shrink0());
    card->Child(actions);
    card->BoundsOut(&p->measured);

    // under the annotation, above it when there is no room
    float k = CanvasScale(win);
    Rect r = dm->CvtToScreen(PageNo(p->annot), GetRect(p->annot));
    float w = p->measured.w > 0 ? p->measured.w : maxW;
    float h = p->measured.h > 0 ? p->measured.h : 80;
    float gap = (float)DpiScale(6);
    float x = ((float)r.x + (float)r.dx / 2) * k - (w / 2);
    float y = (float)(r.y + r.dy) * k + gap;
    if (y + h > (float)win->canvasRc.dy) {
        y = (float)r.y * k - gap - h;
    }
    x = std::max(std::min(x, (float)win->canvasRc.dx - w), 0.f);
    y = std::max(std::min(y, (float)win->canvasRc.dy - h), 0.f);
    card->Absolute()->Left(x)->Top(y);
    return card;
}
