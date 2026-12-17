/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#ifndef SUMATRA_MARKDOWN_VIEW_H
#define SUMATRA_MARKDOWN_VIEW_H

// ng: Markdown pages drawn with gpui elements, where orig shows them in a web
// view. BrowserViewCreateMarkdown() makes a BrowserView that forwards here, so
// the document models and the F1 manual talk to both the same way.

namespace gpui {
struct Ctx;
struct El;
struct TextView;
} // namespace gpui

struct BrowserViewCallback;
struct MainWindow;
struct MarkdownView;

// For a view that isn't a document: colors and font that don't come from the
// document settings. Ctrl+wheel then zooms the view instead of the document.
struct MarkdownLook {
    MarkdownColors colors;
    float fontPx = 16;
};

MarkdownView* MarkdownViewNew(BrowserViewCallback* cb, Str virtualHost);
void MarkdownViewDelete(MarkdownView*);
void MarkdownViewSetWindow(MarkdownView*, MainWindow*);
void MarkdownViewSetLook(MarkdownView*, const MarkdownLook&);

void MarkdownViewNavigate(MarkdownView*, Str url);
// dir: -1 back, 1 forward
bool MarkdownViewCanGo(MarkdownView*, int dir);
void MarkdownViewGo(MarkdownView*, int dir);

// shows the page again, from a new source, at the same place
void MarkdownViewReload(MarkdownView*);

void MarkdownViewSetZoom(MarkdownView*, int percent);
// dir: 1 larger, -1 smaller, 0 back to 100%
void MarkdownViewZoomStep(MarkdownView*, int dir);
Point MarkdownViewScrollPos(MarkdownView*);
void MarkdownViewSetScrollPos(MarkdownView*, Point pos);
void MarkdownViewScrollKey(MarkdownView*, int vk);

bool MarkdownViewIsLoaded(MarkdownView*);
void MarkdownViewSelectAll(MarkdownView*);
void MarkdownViewCopySelection(MarkdownView*);

void MarkdownViewFindStart(MarkdownView*, Str term, bool matchCase, bool wholeWord, int gen, int gotoIdx);
void MarkdownViewFindAllPages(MarkdownView*, const StrVec& pageUrls, Str term, bool matchCase, bool wholeWord, int gen);
void MarkdownViewFindGoto(MarkdownView*, int idx);
// dir: 1 the next match, -1 the previous one
void MarkdownViewFindStep(MarkdownView*, int dir);
void MarkdownViewFindClear(MarkdownView*);

gpui::El* MarkdownViewBuild(MarkdownView*, gpui::Ctx* cx);

// "a/page.html" + "img/x.png" -> "a/img/x.png", the way a browser joins them
TempStr ResolveMarkdownUrlTemp(Str base, Str url);

#endif
