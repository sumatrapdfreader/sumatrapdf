/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"

#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Timer.h"
#include "base/UITask.h"

#include "gui/UIModels.h"
#include "gui/BrowserView.h"

#include "EngineBase.h"
#include "EngineAll.h"
#include "MainWindow.h"
#include "MarkdownToc.h"
#include "SumatraPDF.h"
#include "Commands.h"
#include "Menu.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/MarkdownView.h"

#include "SumatraLog.h"

// a picture the page shows; its bytes live as long as the page
struct PageImage {
    Str uri;  // owned, as the document wrote it
    Str data; // owned; empty when there is none
    u64 id = 0;
};

struct PageVisit {
    Str url; // owned, with its #fragment
    int scrollY = 0;
};

struct TextMatch {
    int start = 0;
    int end = 0;
};

struct PageView;

struct MarkdownView {
    int id = 0;
    BrowserViewCallback* cb = nullptr;
    MainWindow* win = nullptr;
    Str virtualHost; // owned

    // set by the first build
    gp::App* app = nullptr;
    gp::Window* gpuiWin = nullptr;
    gp::Entity<PageView> view;
    gp::Entity<gp::TextViewState> text;
    gp::Bounds bounds = {};

    Str url;      // owned, without the host and the #fragment
    Str fragment; // owned, where to go once the page is parsed
    Str source;   // owned, not given to `text` yet
    bool hasSource = false;
    // the callback hasn't heard yet that the page is shown
    bool loading = false;
    int loadNo = 0;
    int zoom = 100;
    // the zoom of the last frame, and a position to go to once zoom is drawn
    int drawnZoom = 0;
    int pendingScrollY = -1;
    bool hasLook = false;
    MarkdownLook look;
    // scroll here once loaded (Back, Forward); -1: the top or the fragment
    int wantScrollY = -1;

    Vec<PageVisit> visits;
    int visitIdx = -1;
    Vec<PageImage> images;

    Vec<TextMatch> matches;
    int matchIdx = -1;
    int findGen = 0;
    int findAllGen = 0;
};

static Vec<MarkdownView*> gViews;
static int gLastViewId = 0;

static MarkdownView* ViewById(int id) {
    for (MarkdownView* v : gViews) {
        if (v->id == id) {
            return v;
        }
    }
    return nullptr;
}

struct PageView {
    MarkdownView* v = nullptr;

    static void OnLink(PageView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t href);
    static void OnCopy(PageView* self, gp::Ctx* cx, const gp::ActionEvent*);
    static void OnSelectAll(PageView* self, gp::Ctx* cx, const gp::ActionEvent*);
    static void OnWheel(PageView* self, gp::Ctx* cx, const gp::ScrollWheelEvent* ev);
};

static uint32_t ActCopy() {
    static uint32_t id = gp::ActionOf(GStrL("markdown::Copy"));
    return id;
}

static uint32_t ActSelectAll() {
    static uint32_t id = gp::ActionOf(GStrL("markdown::SelectAll"));
    return id;
}

static gp::TextViewState* TextOf(MarkdownView* v) {
    return v->app ? v->text.Get(v->app) : nullptr;
}

static void Redraw(MarkdownView* v) {
    if (v->gpuiWin) {
        gp::AppInvalidate(v->gpuiWin);
    } else if (v->win) {
        AppShellInvalidate(v->win);
    }
}

// --- urls --------------------------------------------------------------------

static Str UrlWithoutFragment(Str url) {
    int at = str::IndexOfChar(url, '#');
    return at >= 0 ? Str(url.s, at) : url;
}

static bool UrlHasScheme(Str url) {
    for (int i = 0; i < len(url); i++) {
        char c = url.s[i];
        if (c == ':') {
            return i > 1;
        }
        if (c == '/' || c == '?' || c == '#') {
            return false;
        }
    }
    return false;
}

TempStr ResolveMarkdownUrlTemp(Str base, Str url) {
    if (str::StartsWith(url, StrL("//"))) {
        return str::JoinTemp(StrL("https:"), url);
    }
    if (UrlHasScheme(url)) {
        return str::DupTemp(url);
    }
    Str page = UrlWithoutFragment(base);
    if (len(url) == 0 || url.s[0] == '#') {
        return str::JoinTemp(page, url);
    }
    int pathLen = 0;
    while (pathLen < len(url) && url.s[pathLen] != '?' && url.s[pathLen] != '#') {
        pathLen++;
    }
    Str rel = Str(url.s, pathLen);
    Str rest = Str(url.s + pathLen, len(url) - pathLen);
    if (len(rel) > 0 && rel.s[0] != '/') {
        int slash = str::LastIndexOfChar(page, '/');
        rel = str::JoinTemp(Str(page.s, slash + 1), rel);
    }
    StrVec parts;
    Split(&parts, rel, StrL("/"));
    StrVec kept;
    for (Str part : parts) {
        if (len(part) == 0 || str::Eq(part, StrL("."))) {
            continue;
        }
        if (!str::Eq(part, StrL(".."))) {
            kept.Append(part);
        } else if (len(kept) > 0) {
            // a browser stops at the root, too
            kept.RemoveAt(len(kept) - 1);
        }
    }
    return str::JoinTemp(JoinTemp(&kept, StrL("/")), rest);
}

static TempStr RelativeToHostTemp(MarkdownView* v, Str url) {
    str::TrimPrefix(url, v->virtualHost);
    while (len(url) > 0 && url.s[0] == '/') {
        url = Str(url.s + 1, len(url) - 1);
    }
    return str::DupTemp(url);
}

// --- loading -----------------------------------------------------------------

static void FreeImages(MarkdownView* v) {
    for (PageImage& img : v->images) {
        str::Free(img.uri);
        str::Free(img.data);
    }
    VecReset(v->images);
}

static void ForgetMatches(MarkdownView* v) {
    VecReset(v->matches);
    v->matchIdx = -1;
}

static void RememberScroll(MarkdownView* v) {
    Point pos = MarkdownViewScrollPos(v);
    if (pos.y >= 0 && v->visitIdx >= 0) {
        v->visits[v->visitIdx].scrollY = pos.y;
    }
}

static void NoteVisit(MarkdownView* v, Str url) {
    if (v->visitIdx >= 0 && str::Eq(v->visits[v->visitIdx].url, url)) {
        return;
    }
    while (len(v->visits) > v->visitIdx + 1) {
        str::Free(VecPop(v->visits).url);
    }
    VecAppend(v->visits, PageVisit{str::Dup(url), 0});
    v->visitIdx++;
}

// Shows url, which is relative to the host. The callback has agreed to it.
static void ShowPage(MarkdownView* v, Str url) {
    Str page = UrlWithoutFragment(url);
    Str fragment = Str(page.s + len(page), len(url) - len(page));
    str::TrimPrefix(fragment, StrL("#"));
    bool samePage = len(v->url) > 0 && str::Eq(v->url, page);
    // the same page without a fragment is a reload
    if (!samePage || len(fragment) == 0 || v->hasSource) {
        Str md = v->cb->GetMarkdownForUrl(page);
        if (str::IsNull(md)) {
            TempStr name = path::GetBaseNameTemp(url::DecodeTemp(page));
            md = str::Dup(fmt(Tr("File %s not found").s, fmt("`%s`", name)));
        }
        str::Free(v->source);
        v->source = md;
        v->hasSource = true;
        FreeImages(v);
        ForgetMatches(v);
    }
    str::ReplaceWithCopy(&v->fragment, url::DecodeTemp(fragment));
    str::ReplaceWithCopy(&v->url, page);
    v->loading = true;
    v->loadNo++;
    Redraw(v);
}

void MarkdownViewNavigate(MarkdownView* v, Str url) {
    url = RelativeToHostTemp(v, url);
    if (len(url) == 0 || !v->cb->OnBeforeNavigate(url, false)) {
        return;
    }
    RememberScroll(v);
    v->wantScrollY = -1;
    NoteVisit(v, url);
    ShowPage(v, url);
}

void MarkdownViewReload(MarkdownView* v) {
    if (len(v->url) == 0) {
        return;
    }
    Point pos = MarkdownViewScrollPos(v);
    if (pos.y >= 0) {
        v->wantScrollY = pos.y;
    }
    ShowPage(v, str::DupTemp(v->url));
}

bool MarkdownViewCanGo(MarkdownView* v, int dir) {
    int to = v->visitIdx + dir;
    return to >= 0 && to < len(v->visits);
}

void MarkdownViewGo(MarkdownView* v, int dir) {
    if (!MarkdownViewCanGo(v, dir)) {
        return;
    }
    PageVisit visit = v->visits[v->visitIdx + dir];
    if (!v->cb->OnBeforeNavigate(visit.url, false)) {
        return;
    }
    RememberScroll(v);
    v->visitIdx += dir;
    v->wantScrollY = visit.scrollY;
    ShowPage(v, visit.url);
}

// where the heading that #id names is in the source, or -1
static int FindHeading(const gp::MdNode* n, Str id) {
    for (; n; n = n->next) {
        if (n->kind == gp::MdKind::Heading && n->leafStart >= 0) {
            str::Builder title;
            for (const gp::MdRun* run = n->runFirst; run; run = run->next) {
                title.Append(FromGpui(run->text));
            }
            Str headingId = MarkdownHeadingId(ToStr(title));
            bool found = str::Eq(headingId, id);
            str::Free(headingId);
            if (found) {
                return n->leafStart;
            }
        }
        int nested = FindHeading(n->first, id);
        if (nested >= 0) {
            return nested;
        }
    }
    return -1;
}

// where id="x" or name="x" of raw HTML is in the source, or -1
static int FindHtmlAnchor(Str source, Str id) {
    Str attrs[] = {StrL("id"), StrL("name")};
    Str quotes[] = {StrL("\""), StrL("'")};
    for (Str attr : attrs) {
        for (Str q : quotes) {
            int at = str::IndexOf(source, fmt("%s=%s%s%s", attr, q, id, q));
            if (at >= 0) {
                return at;
            }
        }
    }
    return -1;
}

static void GoToFragment(MarkdownView* v) {
    gp::TextViewState* st = TextOf(v);
    Str id = v->fragment;
    if (!st || len(id) == 0) {
        return;
    }
    gp::RenderedText text = st->RenderedText();
    const gp::MdNode* doc = st->ParsedDocument();
    int at = FindHeading(doc ? doc->first : nullptr, id);
    if (at < 0) {
        at = FindHtmlAnchor(FromGpui(text.source), id);
    }
    // the first text drawn from there on
    gp::Span range;
    if (at >= 0 && text.RangeForSource(gp::Span{at, text.source.len}, &range)) {
        st->RevealRangeAt(gp::Span{range.start, range.start}, 0, true, v->app, v->gpuiWin);
    }
}

struct PageLoaded {
    int viewId = 0;
    int loadNo = 0;
};

// The page is parsed. Posted: the callback changes the window, whose frame was
// still being built when the parse ended.
static void OnPageLoaded(PageLoaded* d) {
    AutoDelete delData(d);
    MarkdownView* v = ViewById(d->viewId);
    if (!v || v->loadNo != d->loadNo) {
        return;
    }
    TempStr url = str::DupTemp(v->url);
    if (len(v->fragment) > 0) {
        url = fmt("%s#%s", v->url, v->fragment);
    }
    v->cb->OnDocumentComplete(url);
    if (v->wantScrollY >= 0) {
        MarkdownViewSetScrollPos(v, Point(0, v->wantScrollY));
    } else {
        GoToFragment(v);
    }
    Redraw(v);
}

bool MarkdownViewIsLoaded(MarkdownView* v) {
    return TextOf(v) && !v->loading;
}

// --- scrolling ---------------------------------------------------------------

void MarkdownViewSetZoom(MarkdownView* v, int percent) {
    if (v->zoom == percent) {
        return;
    }
    // the list keeps its first visible block in place when the sizes change
    v->zoom = percent;
    Redraw(v);
}

void MarkdownViewZoomStep(MarkdownView* v, int dir) {
    static const int steps[] = {25, 33, 50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300, 400, 500};
    int zoom = dir == 0 ? 100 : v->zoom;
    if (dir > 0) {
        for (int step : steps) {
            if (step > v->zoom) {
                zoom = step;
                break;
            }
        }
    } else if (dir < 0) {
        for (int step : steps) {
            if (step < v->zoom) {
                zoom = step;
            }
        }
    }
    MarkdownViewSetZoom(v, zoom);
}

// in pixels at 100%, as a web view reports it
Point MarkdownViewScrollPos(MarkdownView* v) {
    gp::TextViewState* st = TextOf(v);
    if (!st || v->loading) {
        return Point(-1, -1);
    }
    if (v->pendingScrollY >= 0) {
        return Point(0, v->pendingScrollY);
    }
    int zoom = v->drawnZoom > 0 ? v->drawnZoom : v->zoom;
    return Point(0, (int)roundf(st->scrollY * 100.f / (float)zoom));
}

void MarkdownViewSetScrollPos(MarkdownView* v, Point pos) {
    gp::TextViewState* st = TextOf(v);
    if (!st || pos.y < 0) {
        return;
    }
    if (v->drawnZoom == v->zoom) {
        st->scrollY = (float)pos.y * (float)v->zoom / 100.f;
    } else {
        v->pendingScrollY = pos.y;
    }
    Redraw(v);
}

// one arrow key, as in a web view. A page key uses the view's height instead.
constexpr float kArrowStep = 40;

void MarkdownViewScrollKey(MarkdownView* v, int vk) {
    gp::TextViewState* st = TextOf(v);
    if (!st) {
        return;
    }
    v->pendingScrollY = -1;
    float y = st->scrollY;
    switch (vk) {
        case VK_DOWN:
            y += kArrowStep;
            break;
        case VK_UP:
            y -= kArrowStep;
            break;
        case VK_NEXT:
            y += v->bounds.h;
            break;
        case VK_PRIOR:
            y -= v->bounds.h;
            break;
        case VK_HOME:
            y = 0;
            break;
        case VK_END:
            // layout stops at the end
            y = 1e7f;
            break;
        default:
            return;
    }
    st->scrollY = std::max(y, 0.f);
    Redraw(v);
}

// --- selection ---------------------------------------------------------------

void MarkdownViewSelectAll(MarkdownView* v) {
    gp::TextViewState* st = TextOf(v);
    if (st) {
        st->SelectAll(v->gpuiWin, v->app);
        Redraw(v);
    }
}

void MarkdownViewCopySelection(MarkdownView* v) {
    if (v->gpuiWin) {
        gp::WindowSelectionCopy(v->gpuiWin);
    }
}

void PageView::OnCopy(PageView* self, gp::Ctx*, const gp::ActionEvent*) {
    MarkdownViewCopySelection(self->v);
}

void PageView::OnSelectAll(PageView* self, gp::Ctx*, const gp::ActionEvent*) {
    MarkdownViewSelectAll(self->v);
}

// --- find --------------------------------------------------------------------

constexpr int kMaxMatches = 5000;

static bool IsFindWordChar(int c) {
    return c == '_' || IsAlNumW(c);
}

static void FindInText(Str text, Str term, bool matchCase, bool wholeWord, Vec<TextMatch>& out) {
    auto fold = [&](int c) { return matchCase ? c : FoldCaseRune(c); };
    Vec<int> want;
    for (int i = 0; i < len(term);) {
        VecAppend(want, fold(Utf8CodepointNext(term, i)));
    }
    int n = len(want);
    if (n == 0) {
        return;
    }
    int prev = ' ';
    for (int at = 0; at < len(text) && len(out) < kMaxMatches;) {
        int end = at;
        int nSame = 0;
        while (nSame < n && end < len(text) && fold(Utf8CodepointNext(text, end)) == want[nSame]) {
            nSame++;
        }
        bool found = nSame == n;
        if (found && wholeWord) {
            int after = end;
            int c = end < len(text) ? Utf8CodepointNext(text, after) : ' ';
            found = !IsFindWordChar(prev) && !IsFindWordChar(c);
        }
        if (found) {
            VecAppend(out, TextMatch{at, end});
            int back = end;
            prev = Utf8CodepointPrev(text, back);
            at = end;
        } else {
            prev = Utf8CodepointNext(text, at);
        }
    }
}

struct FindReport {
    int viewId = 0;
    int gen = 0;
    int current = 0;
    int total = 0;
};

static void SendFindReport(FindReport* d) {
    AutoDelete delData(d);
    MarkdownView* v = ViewById(d->viewId);
    if (v) {
        v->cb->OnFindResult(d->gen, d->current, d->total);
    }
}

// posted: a web view answers later, too
static void ReportFind(MarkdownView* v) {
    auto* d = new FindReport{v->id, v->findGen, v->matchIdx + 1, len(v->matches)};
    uitask::Post(MkFunc0<FindReport>(SendFindReport, d), "MarkdownFindReport");
}

// the colors of BrowserViewCommon.cpp's ::highlight()
constexpr Color kFindBg = MkRgb(0xff, 0xee, 0x70);
constexpr Color kFindCurrentBg = MkRgb(0xff, 0x96, 0x32);
// under light text, whose color a highlight can't change
constexpr Color kFindDarkBg = MkRgb(0x6e, 0x62, 0x00);
constexpr Color kFindDarkCurrentBg = MkRgb(0xb0, 0x55, 0x00);

static MarkdownColors PageColors(MarkdownView* v) {
    return v->hasLook ? v->look.colors : GetMarkdownColors();
}

static void ShowMatches(MarkdownView* v) {
    gp::TextViewState* st = TextOf(v);
    if (!st) {
        return;
    }
    if (len(v->matches) == 0) {
        st->ClearRangeHighlights(v->app, v->gpuiWin);
        return;
    }
    bool isDark = !IsLightColor(PageColors(v).bg);
    Color bg = isDark ? kFindDarkBg : kFindBg;
    Color currentBg = isDark ? kFindDarkCurrentBg : kFindCurrentBg;
    Vec<gp::RangeHighlight> marks;
    for (int i = 0; i < len(v->matches); i++) {
        const TextMatch& m = v->matches[i];
        Color c = i == v->matchIdx ? currentBg : bg;
        VecAppend(marks, gp::RangeHighlight::New(gp::Span{m.start, m.end}, ToGpui(c)));
    }
    st->SetRangeHighlights(marks.els, len(marks), v->app, v->gpuiWin);
}

static void SetMatch(MarkdownView* v, int idx) {
    int n = len(v->matches);
    v->matchIdx = n > 0 ? ((idx % n) + n) % n : -1;
    ShowMatches(v);
    gp::TextViewState* st = TextOf(v);
    if (st && n > 0) {
        const TextMatch& m = v->matches[v->matchIdx];
        // a match that is out of sight goes a third down the view
        st->RevealRangeAt(gp::Span{m.start, m.end}, 1.f / 3, false, v->app, v->gpuiWin);
    }
    Redraw(v);
}

// the first match at or below the top of the view
static int FirstMatchInView(MarkdownView* v, gp::TextViewState* st, const gp::RenderedText& text) {
    gp::SourceHit hit;
    gp::Point top = {v->bounds.x + 1, v->bounds.y + 1};
    gp::Span seen;
    if (st->scrollY <= 0 || !st->SourceOffsetForPoint(v->gpuiWin, top, &hit) ||
        !text.RangeForSource(gp::Span{hit.Offset(), text.source.len}, &seen)) {
        return 0;
    }
    for (int i = 0; i < len(v->matches); i++) {
        if (v->matches[i].end > seen.start) {
            return i;
        }
    }
    return 0;
}

void MarkdownViewFindStart(MarkdownView* v, Str term, bool matchCase, bool wholeWord, int gen, int gotoIdx) {
    if (!MarkdownViewIsLoaded(v)) {
        return;
    }
    gp::TextViewState* st = TextOf(v);
    v->findGen = gen;
    ForgetMatches(v);
    gp::RenderedText text = st->RenderedText();
    FindInText(FromGpui(text.text), term, matchCase, wholeWord, v->matches);
    if (gotoIdx < 0) {
        gotoIdx = FirstMatchInView(v, st, text);
    }
    SetMatch(v, std::min(gotoIdx, std::max(len(v->matches) - 1, 0)));
    ReportFind(v);
}

void MarkdownViewFindGoto(MarkdownView* v, int idx) {
    SetMatch(v, idx);
    ReportFind(v);
}

void MarkdownViewFindStep(MarkdownView* v, int dir) {
    if (len(v->matches) > 0) {
        SetMatch(v, v->matchIdx + dir);
    }
}

void MarkdownViewFindClear(MarkdownView* v) {
    ForgetMatches(v);
    ShowMatches(v);
    Redraw(v);
}

struct FindAllPages {
    int viewId = 0;
    int gen = 0;
    StrVec urls;
    Str term; // owned
    bool matchCase = false;
    bool wholeWord = false;
    int page = 0;
    int nRecords = 0;
    str::Builder records;

    ~FindAllPages() { str::Free(term); }
};

// the text around a match, as kFindInPageJs' makeSnippet()
static void AppendSnippet(str::Builder& out, Str text, const TextMatch& m) {
    constexpr int kContext = 40;
    int from = m.start;
    int to = m.end;
    for (int i = 0; i < kContext && from > 0; i++) {
        Utf8CodepointPrev(text, from);
    }
    for (int i = 0; i < kContext && to < len(text); i++) {
        Utf8CodepointNext(text, to);
    }
    if (from > 0) {
        out.Append(StrL("..."));
    }
    Str part = Str(text.s + from, to - from);
    str::TrimWsBoth(part);
    bool wasSpace = false;
    for (int i = 0; i < len(part); i++) {
        bool isSpace = (u8)part.s[i] <= ' ';
        if (!isSpace) {
            out.AppendChar(part.s[i]);
        } else if (!wasSpace) {
            out.AppendChar(' ');
        }
        wasSpace = isSpace;
    }
    if (to < len(text)) {
        out.Append(StrL("..."));
    }
}

static void FindInPage(FindAllPages* d, Str md) {
    gp::Arena* arena = gp::ArenaNew();
    const gp::MdNode* doc = gp::MdParse(arena, ToGpui(md));
    gp::RenderedIndex* index = gp::RenderedIndexNew(doc, ToGpui(md));
    Str text = FromGpui(gp::RenderedIndexText(index));
    Vec<TextMatch> found;
    FindInText(text, d->term, d->matchCase, d->wholeWord, found);
    for (int i = 0; i < len(found) && d->nRecords < kMaxMatches; i++) {
        if (d->nRecords > 0) {
            d->records.AppendChar('\x1e');
        }
        d->records.Append(fmt("%d\x1f%d\x1f", d->page + 1, i));
        AppendSnippet(d->records, text, found[i]);
        d->nRecords++;
    }
    gp::RenderedIndexFree(index);
    gp::ArenaDelete(arena);
}

// some of the pages at a time: a folder can have thousands of them
static void FindAllPagesStep(FindAllPages* d) {
    MarkdownView* v = ViewById(d->viewId);
    if (!v || v->findAllGen != d->gen) {
        delete d;
        return;
    }
    constexpr double kSliceMs = 15;
    auto start = TimeGet();
    auto isDone = [&] { return d->page >= len(d->urls) || d->nRecords >= kMaxMatches; };
    while (!isDone() && TimeSinceInMs(start) < kSliceMs) {
        Str md = v->cb->GetMarkdownForUrl(RelativeToHostTemp(v, d->urls.At(d->page)));
        FindInPage(d, md);
        str::Free(md);
        d->page++;
    }
    if (!isDone()) {
        uitask::Post(MkFunc0<FindAllPages>(FindAllPagesStep, d), "MarkdownFindAllPages");
        return;
    }
    v->cb->OnFindAllResult(fmt("%d %d %s", d->gen, d->nRecords, ToStr(d->records)));
    delete d;
}

void MarkdownViewFindAllPages(MarkdownView* v, const StrVec& pageUrls, Str term, bool matchCase, bool wholeWord,
                              int gen) {
    auto* d = new FindAllPages;
    d->viewId = v->id;
    d->gen = gen;
    for (int i = 0; i < len(pageUrls); i++) {
        d->urls.Append(pageUrls.At(i));
    }
    d->term = str::Dup(term);
    d->matchCase = matchCase;
    d->wholeWord = wholeWord;
    v->findAllGen = gen;
    uitask::Post(MkFunc0<FindAllPages>(FindAllPagesStep, d), "MarkdownFindAllPages");
}

// --- the element -------------------------------------------------------------

struct LinkClicked {
    int viewId = 0;
    Str href; // owned

    ~LinkClicked() { str::Free(href); }
};

static void RunLinkClicked(LinkClicked* d) {
    AutoDelete delData(d);
    MarkdownView* v = ViewById(d->viewId);
    if (!v) {
        return;
    }
    TempStr url = ResolveMarkdownUrlTemp(v->url, d->href);
    // Archive pages keep their .md names, just like their links.
    TempStr page = v->cb->ServesHtml(url) ? TempStr{} : MarkdownPageLinkTemp(url);
    MarkdownViewNavigate(v, len(page) > 0 ? page : url);
}

// posted: the link can close this tab, and gpui is in the middle of the click
void PageView::OnLink(PageView* self, gp::Ctx*, const gp::ClickEvent*, int64_t href) {
    auto* d = new LinkClicked;
    d->viewId = self->v->id;
    d->href = str::Dup(Str((char*)href));
    uitask::Post(MkFunc0<LinkClicked>(RunLinkClicked, d), "MarkdownLinkClicked");
}

// Ctrl+wheel zooms, as in a web view
void PageView::OnWheel(PageView* self, gp::Ctx* cx, const gp::ScrollWheelEvent* ev) {
    bool isZoom = OS_DARWIN ? ev->modifiers.platform : ev->modifiers.control;
    if (!isZoom || ev->deltaY == 0) {
        return;
    }
    gp::WindowStopPropagation(cx);
    if (self->v->hasLook) {
        MarkdownViewZoomStep(self->v, ev->deltaY > 0 ? 1 : -1);
        return;
    }
    MainWindow* win = self->v->win;
    if (IsMainWindowValid(win)) {
        ExecuteCmd(win, ev->deltaY > 0 ? CmdZoomIn : CmdZoomOut);
    }
}

// The document's own pictures come from the callback, which keeps them inside
// the document's folder. Pictures on the web are gpui's to fetch.
static gp::ImageSource ImageFor(gp::Str gpuiUri, void* data) {
    auto* v = (MarkdownView*)data;
    Str uri = FromGpui(gpuiUri);
    if (str::StartsWithI(uri, StrL("data:")) || str::StartsWithI(uri, StrL("https://")) ||
        str::StartsWithI(uri, StrL("http://"))) {
        if (!v->cb->AllowRemoteMarkdownImages()) return {};
        return gp::ImageSource::FromResource(gpuiUri);
    }
    if (UrlHasScheme(uri)) {
        return {};
    }
    PageImage* img = nullptr;
    for (PageImage& it : v->images) {
        if (str::Eq(it.uri, uri)) {
            img = &it;
            break;
        }
    }
    if (!img) {
        PageImage fresh;
        fresh.uri = str::Dup(uri);
        fresh.data = str::Dup(v->cb->GetDataForUrl(ResolveMarkdownUrlTemp(v->url, uri)));
        fresh.id = gp::ImageContentId((const u8*)fresh.data.s, len(fresh.data));
        VecAppend(v->images, fresh);
        img = &v->images[len(v->images) - 1];
    }
    if (len(img->data) == 0) {
        return {};
    }
    return gp::ImageSource::FromImage((const u8*)img->data.s, len(img->data), img->id);
}

// the sizes of MarkdownToc.cpp's kMarkdownPageCssFmt at the current zoom
struct PageLook {
    float font = 0;
    MarkdownColors colors;
    int nCode = 0;
};

static uint32_t HeadingLook(uint8_t level, gp::Style* style, void* data) {
    auto* look = (const PageLook*)data;
    static const float scales[] = {2, 1.5f, 1.17f, 1, 0.83f, 0.67f};
    float font = look->font * scales[limitValue((int)level, 1, 6) - 1];
    style->fontSize = font;
    // 1.5rem above, 1rem below; the block before has 1rem under it already
    style->margin = gp::Edges::New(0, 0, look->font * 0.5f, look->font);
    style->pad = {};
    uint32_t fields = gp::StyleFieldFontSize | gp::StyleFieldMargin | gp::StyleFieldPad;
    if (level <= 2) {
        style->pad = gp::Edges::New(0, 0, 0, font * 0.3f);
        style->borderB = 1;
        style->borderColor = ToGpui(look->colors.border);
        fields |= gp::StyleFieldBorderB | gp::StyleFieldBorderColor;
    }
    return fields;
}

// gpui's own, but for the page's colors: a page can be dark in a light app
static void CodeColors(void* data, const gp::CodeBlock* block, gp::Arena* a, gp::ArenaVec<gp::CodeHighlight>* out) {
    auto* look = (PageLook*)data;
    gpc::SyntaxLang lang = gpc::SyntaxLangFor(block->Lang());
    if (lang == gpc::SyntaxLangNone) {
        return;
    }
    gp::ThemeMode mode = IsLightColor(look->colors.bg) ? gp::ThemeMode::Light : gp::ThemeMode::Dark;
    gp::Str code = block->Code();
    gpc::SyntaxLexer lexer;
    gpc::SyntaxLexStart(&lexer, lang, code);
    while (gpc::SyntaxLexNext(&lexer)) {
        gp::CodeHighlight span;
        span.start = (int)(lexer.text.s - code.s);
        span.end = span.start + lexer.text.len;
        span.color = gpc::SyntaxTokColor(lexer.tok, mode, ToGpui(look->colors.fg));
        if (span.color.a && span.end > span.start) {
            out->Append(a, span);
        }
    }
}

// orig's language label and copy button
static gp::El* CodeActions(gp::Ctx* cx, void* data, gp::Str code, gp::Str lang) {
    auto* look = (PageLook*)data;
    gp::Str id = GpuiDup(cx->a, fmt("markdown-copy-%d", look->nCode++));
    gp::El* row = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(6);
    if (lang.len > 0) {
        row->Child(gp::TextEl(cx->a, lang)->Font(look->font * 0.8f)->Fg(ToGpui(look->colors.muted)));
    }
    // the app's theme may be dark while the page is light
    row->Child(gpc::Clipboard::New(cx, id)->Value(code)->IntoEl()->Fg(ToGpui(look->colors.muted)));
    return row;
}

static gp::El* BuildPage(MarkdownView* v, gp::Ctx* cx) {
    auto* look = gp::ArenaNew<PageLook>(cx->a);
    WebDocStyle doc;
    if (!v->hasLook) {
        doc = GetWebDocStyle(FileType::Markdown);
    }
    float zoom = (float)v->zoom / 100.f;
    // the setting is in points
    float defaultFont = v->hasLook ? v->look.fontPx : 16.f;
    float font = (doc.fontSize > 0 ? doc.fontSize * 96.f / 72.f : defaultFont) * zoom;
    float line = doc.lineSpacing > 0 ? doc.lineSpacing : 1.5f;
    look->font = font;
    look->colors = PageColors(v);
    const MarkdownColors& col = look->colors;
    u8 codeFont = gp::FontFamilyIntern(gp::ThemeNow(cx->app).monoFontFamily);

    gp::Style code;
    code.pad = gp::Edges::New(16 * zoom, 16 * zoom, 16 * zoom, 16 * zoom);
    code.radius = 6 * zoom;
    code.fontFamily = codeFont;
    gp::Style inlineCode;
    inlineCode.fontFamily = codeFont;
    inlineCode.fontSize = font * 0.85f;
    inlineCode.radius = 6 * zoom;
    gp::Style cell;
    cell.pad = gp::Edges::New(13 * zoom, 13 * zoom, 6 * zoom, 6 * zoom);
    gp::Style quote;
    quote.pad = gp::Edges::New(font, font, 0, 0);
    quote.borderL = font * 0.25f;
    gp::TextViewStyle style = gp::TextViewStyle::Default();
    style.WithForeground(ToGpui(col.fg))
        .WithMutedForeground(ToGpui(col.muted))
        .WithBorder(ToGpui(col.border))
        .WithLink(ToGpui(col.link))
        .WithCodeBackground(ToGpui(col.codeBg))
        .WithCodeBlock(code, gp::StyleFieldPad | gp::StyleFieldRadius | gp::StyleFieldFontFamily)
        .WithInlineCode(inlineCode, gp::StyleFieldFontFamily)
        .WithInlineCodeStyle(inlineCode, gp::StyleFieldFontSize | gp::StyleFieldRadius)
        .WithTableCell(cell, gp::StyleFieldPad)
        .WithBlockquoteStyle(quote, gp::StyleFieldPad | gp::StyleFieldBorderL)
        .WithHeading(&HeadingLook, look)
        .WithDark(!IsLightColor(col.bg));
    style.tableBackground = ToGpui(col.bg);
    style.hasTableBackground = true;

    float maxW = (float)(doc.maxContentWidth > 0 ? doc.maxContentWidth : 980) * zoom;
    gp::TextView* view = gp::TextView::New(cx, v->text)
                             ->Font(font)
                             ->Style(style)
                             ->ParagraphGap(font)
                             ->BodyLineHeight(line)
                             ->DecimalLists()
                             ->ContentInset(gp::Edges::New(3 * font, 3 * font, 2 * font, 2 * font), maxW)
                             ->Scrollable()
                             ->Selectable()
                             ->ImageSource(&ImageFor, v)
                             ->CodeBlockActions(&CodeActions, look)
                             ->CodeBlockHighlighter(&CodeColors, look)
                             ->CodeBlockScroll()
                             ->OnLink(gp::ListenTo(v->view, &PageView::OnLink, (int64_t)0));
    view->codeFont = font * 0.85f;
    gp::El* el = view->IntoEl()->Id(GStrL("markdown-page"))->W(gp::kFill)->H(gp::kFill)->MinW(0);
    gp::El* box = gp::Div(cx->a)->FlexCol()->SizeFull()->LineHeight(line)->Child(el);
    if (len(doc.fontName) > 0) {
        box->FontFamily(GpuiDup(cx->a, doc.fontName));
    }
    return box;
}

gp::El* MarkdownViewBuild(MarkdownView* v, gp::Ctx* cx) {
    v->app = cx->app;
    v->gpuiWin = cx->win;
    if (!v->view.IsValid()) {
        v->view = gp::EntityNewState<PageView>(cx->app);
        v->view.Get(cx)->v = v;
        v->text = gp::TextViewState::Markdown(cx->app, GStrL(""));
        v->text.Get(cx)->SetHitTestable(true, cx->app);
    }
    if (v->hasSource) {
        gp::TextViewState* st = v->text.Get(cx);
        st->ClearSelection(cx->win, cx->app);
        st->ClearRangeHighlights(cx->app);
        st->SetText(ToGpui(v->source), cx->app, cx->win);
        st->scrollY = 0;
        v->pendingScrollY = -1;
        str::FreePtr(&v->source);
        v->hasSource = false;
    }

    if (v->pendingScrollY >= 0) {
        if (v->drawnZoom == v->zoom) {
            v->text.Get(cx)->scrollY = (float)v->pendingScrollY * (float)v->zoom / 100.f;
            v->pendingScrollY = -1;
        } else {
            gp::WindowRequestAnimationFrame(cx->win);
        }
    }
    v->drawnZoom = v->zoom;
    gp::El* page = BuildPage(v, cx);
    if (v->loading && v->text.Get(cx)->CopyDocumentReady()) {
        v->loading = false;
        auto* d = new PageLoaded{v->id, v->loadNo};
        uitask::Post(MkFunc0<PageLoaded>(OnPageLoaded, d), "MarkdownPageLoaded");
    }

    gpc::PopupMenu* menu = TrackPopup(cx, gpc::PopupMenu::New(cx, GStrL("markdown-menu"))->MinW(180));
    menu->MenuWithAction(GpuiDup(cx->a, ParseMenuAccelTextTemp(Tr("&Copy")).display), ActCopy(), 0);
    menu->Disabled(!gp::WindowSelectionHas(cx->win));
    menu->MenuWithAction(GpuiDup(cx->a, ParseMenuAccelTextTemp(Tr("Select &All")).display), ActSelectAll(), 0);
    gp::El* body = gpc::ContextMenu::New(cx, GStrL("markdown-ctx"))->Child(page)->Menu(menu)->IntoEl();
    body->OnAction(ActCopy(), gp::ListenTo(v->view, &PageView::OnCopy));
    body->OnAction(ActSelectAll(), gp::ListenTo(v->view, &PageView::OnSelectAll));
    return gp::Div(cx->a)
        ->FlexCol()
        ->SizeFull()
        ->MinH(0)
        ->Bg(ToGpui(PageColors(v).bg))
        ->BoundsOut(&v->bounds)
        ->CaptureScrollWheel(gp::ListenTo(v->view, &PageView::OnWheel))
        ->Child(body);
}

// --- lifetime ----------------------------------------------------------------

MarkdownView* MarkdownViewNew(BrowserViewCallback* cb, Str virtualHost) {
    auto* v = new MarkdownView;
    v->id = ++gLastViewId;
    v->cb = cb;
    v->virtualHost = str::Dup(virtualHost);
    VecAppend(gViews, v);
    return v;
}

void MarkdownViewDelete(MarkdownView* v) {
    if (!v || VecRemove(gViews, v) < 0) {
        return;
    }
    if (v->app) {
        gp::EntityDrop(v->app, v->text.id);
        gp::EntityDrop(v->app, v->view.id);
    }
    FreeImages(v);
    for (PageVisit& visit : v->visits) {
        str::Free(visit.url);
    }
    str::Free(v->virtualHost);
    str::Free(v->url);
    str::Free(v->fragment);
    str::Free(v->source);
    delete v;
}

void MarkdownViewSetWindow(MarkdownView* v, MainWindow* win) {
    v->win = win;
}

void MarkdownViewSetLook(MarkdownView* v, const MarkdownLook& look) {
    v->hasLook = true;
    v->look = look;
}
