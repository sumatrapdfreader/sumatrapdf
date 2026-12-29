/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "PdfCreator.h"
#include "DisplayModel.h"
#include "Commands.h"
#include "SumatraPDF.h"
#include "SumatraConfig.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Notifications.h"
#include "Translations.h"
#include "SplitView.h"
#include "ComparePdf.h"

// A zero page number is a gap, never a request to render page zero.
struct PagePair {
    int page[2] = {};
};
struct PdfChange {
    int pair = 0;
    RectF box[2];
};

// Map a point in the original to its counterpart in the revision. Two
// reference points determine translation, uniform scale and rotation.
struct Registration {
    float a = 1, b = 0, tx = 0, ty = 0;
    bool aligned = false;
};

struct PdfComparison {
    // Views and window are used on the UI thread only. The worker keeps
    // both engines alive even if the user closes either tab during a scan.
    DisplayModel* view[2] = {};
    MainWindow* win = nullptr;
    u64 windowId = 0;
    EngineBase* engine[2] = {};
    AtomicInt refs = 1;
    AtomicInt stopped = 0;
    Vec<PagePair> pairs;
    Vec<PdfChange> changes;
    Vec<int> map[2];
    bool ready = false;
    bool syncing = false;
    bool overlay = false;
    bool saving = false;
    int index = -1;
    int opacity = 100;
    Registration reg;
    int aligning = -1;
    int alignPair = -1;
    PointF anchors[4];
    int generation = 0;
    int previewPair = -1;
    int previewRotation = 0;
    bool rendering = false;
    Pixmap* preview = nullptr;

    ~PdfComparison() {
        FreePixmap(preview);
        SafeEngineRelease(&engine[0]);
        SafeEngineRelease(&engine[1]);
    }

    void Release() {
        if (AtomicIntDec(&refs) == 0) {
            delete this;
        }
    }

    bool Stopped() { return AtomicIntGet(&stopped) != 0; }

    bool Active() {
        return !Stopped() && IsMainWindowValidAndNotClosing(win) && win->lifetimeId == windowId && win->AsFixed() &&
               win->AsFixed()->comparison == this && SplitOther(win);
    }

    void ClearPreview() {
        generation++;
        FreePixmap(preview);
        preview = nullptr;
        previewPair = -1;
    }
};

static Pixmap* RenderComparePage(EngineBase* engine, int page, float scale) {
    if (!page) {
        return nullptr;
    }
    RenderPageArgs args(page, scale, 0, nullptr, RenderTarget::Export);
    return PixmapToBgra(engine->RenderPage(args));
}

static float CompareScale(EngineBase* engine, int page, int limit) {
    if (!page) {
        return 2;
    }
    RectF r = engine->PageMediabox(page);
    float longest = std::max(r.dx, r.dy);
    return longest > 0 && isfinite(longest) ? std::min(2.f, (float)limit / longest) : 0;
}

static float PairScale(PdfComparison* c, PagePair pair, int limit) {
    return std::min(CompareScale(c->engine[0], pair.page[0], limit), CompareScale(c->engine[1], pair.page[1], limit));
}

static int Grey(const u8* p) {
    return (29 * p[0] + 150 * p[1] + 77 * p[2] + 128) >> 8;
}

struct PageKey {
    u32 hash = 0;
    u64 words = 0;
    bool image = false;
};

struct WordBox {
    u32 hash;
    Rect box;
};

static void ReadWords(PageText& text, PageKey* key, Vec<WordBox>* words) {
    int pos = 0, glyph = 0, start = -1;
    Rect box;
    while (pos < len(text.text)) {
        int begin = pos;
        int ch = Utf8CodepointNext(text.text, pos);
        bool space = ch <= 32 || ch == 160 || ch == 0x3000;
        if (!space) {
            if (start < 0) {
                start = begin;
            }
            if (words && text.coords && glyph < text.nCodepoints) {
                Rect r = text.coords[glyph];
                if (!r.IsEmpty()) {
                    box = box.IsEmpty() ? r : box.Union(r);
                }
            }
        }
        glyph++;
        if (start >= 0 && (space || pos == len(text.text) || ch >= 0x3000)) {
            u32 h = MurmurHash2(text.text.s + start, (space ? begin : pos) - start);
            if (key) {
                key->words |= (u64)1 << (h % 64);
            }
            if (words) {
                VecAppend(*words, WordBox{h, box});
            }
            box = {};
            start = -1;
        }
    }
}

static bool MakePageKey(EngineBase* engine, int page, PageKey& key) {
    PageText text = engine->ExtractPageText(page);
    key.hash = MurmurHash2(text.text);
    ReadWords(text, &key, nullptr);
    FreePageText(&text);
    if (key.words) {
        return true;
    }
    // A blank text layer carries no information about which scan this is.
    float scale = CompareScale(engine, page, 128);
    Pixmap* p = scale > 0 ? RenderComparePage(engine, page, scale) : nullptr;
    if (!p) {
        return false;
    }
    key.image = true;
    key.hash = MurmurHash2(p->data, p->stride * p->height);
    FreePixmap(p);
    return true;
}

static int BitsSet(u64 v) {
    int n = 0;
    while (v) {
        v &= v - 1;
        n++;
    }
    return n;
}

static int SubstitutionCost(const PageKey& a, const PageKey& b) {
    if (a.hash == b.hash && a.image == b.image) {
        return 0;
    }
    if (a.image || b.image) {
        return 15;
    }
    return 15 - 10 * BitsSet(a.words & b.words) / BitsSet(a.words | b.words);
}

// Edit distance with a gap cost of 10. Keep the two cost rows and one
// byte of traceback per cell. For very long files use a band around the
// diagonal, widening it enough to reach both ends of unequal documents.
static void PairPages(PdfComparison* c, const Vec<PageKey>& a, const Vec<PageKey>& b) {
    int n = len(a), m = len(b);
    if (!n || !m) {
        return;
    }
    int radius = limitValue(8000000 / std::max(n, m), 8, 1024);
    int width = std::min(m + 1, 2 * radius + 1);
    Vec<int> prev, curr, starts;
    Vec<u8> steps;
    VecAppendBlanks(prev, m + 1);
    VecAppendBlanks(curr, m + 1);
    int last = -1;
    for (int i = 0; i <= n; i++) {
        if (c->Stopped()) {
            return;
        }
        int center = (int)((i64)i * m / n);
        int start = limitValue(center - radius, 0, m + 1 - width);
        // Include at least one reachable predecessor even for 1 vs 5000 pages.
        start = std::min(start, last + 1);
        int end = i == n ? m : std::max(center, start + width - 1);
        VecAppend(starts, len(steps) - start);
        int lo = i ? std::max(0, last - width + 1) : 0;
        for (int j = start; j <= end; j++) {
            int best = INT_MAX / 2;
            u8 step = 0;
            if (i == 0) {
                best = j * 10;
                step = 2;
            } else if (j > 0 && j - 1 >= lo && j - 1 <= last) {
                best = prev[j - 1] + SubstitutionCost(a[i - 1], b[j - 1]);
            }
            if (i && j >= lo && j <= last && prev[j] + 10 < best) {
                best = prev[j] + 10;
                step = 1;
            }
            if (j > start && curr[j - 1] + 10 < best) {
                best = curr[j - 1] + 10;
                step = 2;
            }
            curr[j] = best;
            VecAppend(steps, step);
        }
        last = end;
        std::swap(prev, curr);
    }
    int i = n, j = m;
    while (i || j) {
        int step = steps[starts[i] + j];
        PagePair pair;
        if (step != 2) {
            pair.page[0] = i--;
        }
        if (step != 1) {
            pair.page[1] = j--;
        }
        VecAppend(c->pairs, pair);
    }
    std::reverse(c->pairs.begin(), c->pairs.end());
    VecAppendBlanks(c->map[0], n + 1);
    VecAppendBlanks(c->map[1], m + 1);
    for (i = 0; i < len(c->pairs); i++) {
        for (int side = 0; side < 2; side++) {
            int page = c->pairs[i].page[side];
            if (page) {
                c->map[side][page] = i;
            }
        }
    }
}

static RectF WordRange(const Vec<WordBox>& words, int start, int end) {
    Rect box;
    for (int i = start; i < end; i++) {
        Rect r = words[i].box;
        if (!r.IsEmpty()) {
            box = box.IsEmpty() ? r : box.Union(r);
        }
    }
    return ToRectF(box);
}

// Group each run between matching words into a single navigable change.
// Trim common edges before allocating the LCS table. Extremely dense
// pages fall back to one range for the differing middle.
static void CompareWords(PdfComparison* c, int idx, const Vec<WordBox>& a, const Vec<WordBox>& b) {
    int i = 0, n = len(a), m = len(b);
    while (i < n && i < m && a[i].hash == b[i].hash) {
        i++;
    }
    while (n > i && m > i && a[n - 1].hash == b[m - 1].hash) {
        n--;
        m--;
    }
    if (i == n && i == m) {
        return;
    }
    int start = i;
    int width = m - start + 1;
    if ((i64)(n - start + 1) * width > 4000000 || n == i || m == i) {
        VecAppend(c->changes, PdfChange{idx, {WordRange(a, i, n), WordRange(b, i, m)}});
        return;
    }
    Vec<int> table;
    VecAppendBlanks(table, (n - start + 1) * width);
    auto at = [&](int row, int col) -> int& { return table[(row - start) * width + col - start]; };
    for (int x = n - 1; x >= start; x--) {
        for (int y = m - 1; y >= start; y--) {
            at(x, y) = a[x].hash == b[y].hash ? 1 + at(x + 1, y + 1) : std::max(at(x + 1, y), at(x, y + 1));
        }
    }
    int j = start;
    while (i < n || j < m) {
        int x = i, y = j;
        while (i < n || j < m) {
            if (i < n && j < m && a[i].hash == b[j].hash) {
                break;
            }
            if (j == m || (i < n && at(i + 1, j) >= at(i, j + 1))) {
                i++;
            } else {
                j++;
            }
        }
        if (x != i || y != j) {
            VecAppend(c->changes, PdfChange{idx, {WordRange(a, x, i), WordRange(b, y, j)}});
        }
        if (i < n && j < m) {
            i++;
            j++;
        }
    }
}

static const u8* Pixel(Pixmap* p, int x, int y) {
    static const u8 white[] = {255, 255, 255, 255};
    if (!p || x < 0 || y < 0 || x >= p->width || y >= p->height) {
        return white;
    }
    return p->data + (size_t)y * p->stride + x * 4;
}

// Tile the pixel comparison so a small drawing edit has a useful target
// even on a scanned sheet. Merge touching tiles and ignore antialias noise.
static void ComparePixels(PdfComparison* c, int idx, Pixmap* a, Pixmap* b, float scale, int first) {
    int w = std::max(a->width, b->width), h = std::max(a->height, b->height);
    constexpr int tile = 24;
    Vec<Rect> regions;
    for (int y = 0; y < h; y += tile) {
        for (int x = 0; x < w; x += tile) {
            Rect r;
            for (int yy = y; yy < std::min(h, y + tile); yy++) {
                for (int xx = x; xx < std::min(w, x + tile); xx++) {
                    const u8* p = Pixel(a, xx, yy);
                    const u8* q = Pixel(b, xx, yy);
                    if (abs(p[0] - q[0]) + abs(p[1] - q[1]) + abs(p[2] - q[2]) > 48) {
                        Rect pt(xx, yy, 1, 1);
                        r = r.IsEmpty() ? pt : r.Union(pt);
                    }
                }
            }
            if (r.IsEmpty()) {
                continue;
            }
            Rect expanded(r.x - 5, r.y - 5, r.dx + 10, r.dy + 10);
            bool joined = false;
            for (Rect& prev : regions) {
                if (!expanded.Intersect(prev).IsEmpty()) {
                    prev = prev.Union(r);
                    joined = true;
                    break;
                }
            }
            if (!joined) {
                VecAppend(regions, r);
            }
        }
    }
    auto pair = c->pairs[idx];
    RectF boxes[] = {c->engine[0]->PageMediabox(pair.page[0]), c->engine[1]->PageMediabox(pair.page[1])};
    int end = len(c->changes);
    for (Rect r : regions) {
        PdfChange change{idx};
        bool covered = false;
        for (int side = 0; side < 2; side++) {
            RectF box = boxes[side];
            RectF rect(box.x + (r.x - 2) / scale, box.y + (r.y - 2) / scale, (r.dx + 4) / scale, (r.dy + 4) / scale);
            change.box[side] = rect.Intersect(box);
            for (int j = first; j < end && !covered; j++) {
                covered = !change.box[side].Intersect(c->changes[j].box[side]).IsEmpty();
            }
        }
        if (!covered) {
            VecAppend(c->changes, change);
        }
    }
    if (a->width != b->width || a->height != b->height) {
        VecAppend(c->changes, PdfChange{idx, {boxes[0], boxes[1]}});
    }
}

static bool ComparePair(PdfComparison* c, int idx) {
    PagePair pair = c->pairs[idx];
    if (!pair.page[0] || !pair.page[1]) {
        int side = pair.page[0] ? 0 : 1;
        PdfChange change{idx};
        change.box[side] = c->engine[side]->PageMediabox(pair.page[side]);
        VecAppend(c->changes, change);
        return true;
    }
    int first = len(c->changes);
    Vec<WordBox> words[2];
    for (int side = 0; side < 2; side++) {
        PageText text = c->engine[side]->ExtractPageText(pair.page[side]);
        ReadWords(text, nullptr, &words[side]);
        FreePageText(&text);
    }
    CompareWords(c, idx, words[0], words[1]);
    float scale = PairScale(c, pair, 1200);
    if (scale <= 0 || c->Stopped()) {
        return false;
    }
    Pixmap* a = RenderComparePage(c->engine[0], pair.page[0], scale);
    Pixmap* b = RenderComparePage(c->engine[1], pair.page[1], scale);
    bool ok = a && b;
    if (ok) {
        ComparePixels(c, idx, a, b, scale, first);
    }
    FreePixmap(a);
    FreePixmap(b);
    return ok;
}

static bool ScanPages(PdfComparison* c) {
    Vec<PageKey> keys[2];
    for (int side = 0; side < 2; side++) {
        auto* engine = c->engine[side];
        int n = engine->PageCount();
        for (int p = 1; p <= n; p++) {
            AutoArenaSavepoint scratch;
            PageKey key;
            if (c->Stopped() || !MakePageKey(engine, p, key)) {
                return false;
            }
            VecAppend(keys[side], key);
        }
    }
    PairPages(c, keys[0], keys[1]);
    if (!len(c->pairs)) {
        return false;
    }
    for (int i = 0; i < len(c->pairs); i++) {
        AutoArenaSavepoint scratch;
        if (c->Stopped() || !ComparePair(c, i)) {
            return false;
        }
    }
    return !c->Stopped();
}

// The common darkness is grey. Excess darkness in the earlier or later
// sheet is red or blue respectively. The same renderer supplies preview and PDF.
static Pixmap* RenderOverlay(PdfComparison* c, int idx, Registration reg, int opacity, int rotation, float& scale) {
    auto pair = c->pairs[idx];
    scale = PairScale(c, pair, 3200);
    if (!(scale > 0)) {
        return nullptr;
    }
    Pixmap* p = RenderComparePage(c->engine[0], pair.page[0], scale);
    Pixmap* q = RenderComparePage(c->engine[1], pair.page[1], scale);
    defer {
        FreePixmap(p);
        FreePixmap(q);
    };
    if ((!p && pair.page[0]) || (!q && pair.page[1])) {
        return nullptr;
    }
    if (!p || !q) {
        reg = {};
    }
    int w = p ? p->width : q->width, h = p ? p->height : q->height;
    bool sideways = rotation == 90 || rotation == 270;
    Pixmap* out = AllocPixmap(sideways ? h : w, sideways ? w : h);
    if (!out) {
        return nullptr;
    }
    for (int y = 0; y < h; y++) {
        if (c->Stopped()) {
            FreePixmap(out);
            return nullptr;
        }
        for (int x = 0; x < w; x++) {
            float u = reg.a * x - reg.b * y + scale * reg.tx + 0.5f;
            float v = reg.b * x + reg.a * y + scale * reg.ty + 0.5f;
            int oldInk = 255 - Grey(Pixel(p, x, y));
            int newInk = 0;
            if (q && u >= 0 && u < q->width && v >= 0 && v < q->height) {
                newInk = 255 - Grey(Pixel(q, (int)u, (int)v));
            }
            int common = std::min(oldInk, newInk);
            int red = (oldInk - common) * opacity / 100;
            int blue = (newInk - common) * opacity / 100;
            int dx = x, dy = y;
            if (rotation == 90) {
                dx = h - 1 - y;
                dy = x;
            } else if (rotation == 180) {
                dx = w - 1 - x;
                dy = h - 1 - y;
            } else if (rotation == 270) {
                dx = y;
                dy = w - 1 - x;
            }
            u8* dst = out->data + (size_t)dy * out->stride + dx * 4;
            dst[0] = (u8)(255 - common - red - blue / 12);
            dst[1] = (u8)(255 - common - red * 7 / 8 - blue * 3 / 4);
            dst[2] = (u8)(255 - common - blue - red / 8);
            dst[3] = 255;
        }
    }
    return out;
}

static Kind kCompareMessage = "ComparePdf";

static void CompareMessage(MainWindow* win, Str text, bool links = false) {
    NotificationCreateArgs args;
    args.win = win;
    args.tab = win->CurrentTab();
    args.groupId = kCompareMessage;
    args.corner = NotifCorner::BottomLeft;
    args.timeoutMs = kNotif5SecsTimeOut;
    args.msg = links ? fmt("%s   [%s](CmdPrevPdfChange)   [%s](CmdNextPdfChange)   [%s](CmdRevisionOverlay)", text,
                           Tr("Previous"), Tr("Next"), Tr("Overlay"))
                     : text;
    ShowNotification(args);
}

static void SelectChange(PdfComparison* c, int index);

struct CompareJob {
    PdfComparison* c;
    int pair = -1; // -1 scans the documents, unless dest requests a PDF
    int rotation = 0;
    int opacity = 100;
    int generation = 0;
    Registration reg;
    Str dest;
    Pixmap* result = nullptr;
    bool ok = false;

    explicit CompareJob(PdfComparison* state) : c(state) {
        AtomicIntInc(&c->refs);
        generation = c->generation;
        reg = c->reg;
        opacity = c->opacity;
    }
    ~CompareJob() {
        FreePixmap(result);
        str::Free(dest);
        c->Release();
    }
};

static void FinishCompareJob(CompareJob* job) {
    AutoDelete del(job);
    auto* c = job->c;
    if (c->Stopped()) {
        return;
    }
    bool active = c->Active();
    if (len(job->dest)) {
        c->saving = false;
        if (active) {
            CompareMessage(c->win, job->ok ? Tr("Saved revision overlay") : Tr("Could not save revision overlay"));
        }
    } else if (job->pair >= 0) {
        c->rendering = false;
        if (job->generation == c->generation) {
            FreePixmap(c->preview);
            c->preview = std::exchange(job->result, nullptr);
            c->previewPair = job->pair;
            c->previewRotation = job->rotation;
            if (active && !c->preview) {
                ShowWarningNotification(c->win, Tr("Could not render revision overlay"), kNotif5SecsTimeOut);
            }
        }
        if (active) {
            c->view[0]->RepaintDisplay();
        }
    } else if (!job->ok) {
        if (active) {
            ShowWarningNotification(c->win, Tr("Could not compare the two PDFs"), kNotif5SecsTimeOut);
        }
        EndComparison(c->view[0]);
    } else {
        c->ready = true;
        if (active) {
            SyncComparison(c->win->AsFixed());
            if (len(c->changes)) {
                SelectChange(c, 0);
            } else {
                CompareMessage(c->win, Tr("No differences found"));
            }
            RefreshSplit(c->win);
        }
    }
}

static bool ExportOverlay(CompareJob* job) {
    auto* c = job->c;
    PdfCreator pdf;
    for (int i = 0; i < len(c->pairs); i++) {
        AutoArenaSavepoint scratch;
        if (c->Stopped()) {
            return false;
        }
        float scale;
        Pixmap* pix = RenderOverlay(c, i, job->reg, job->opacity, 0, scale);
        bool ok = pix && pdf.AddPageFromPixmap(pix, scale * 72);
        FreePixmap(pix);
        if (!ok) {
            return false;
        }
    }
    return !c->Stopped() && pdf.SaveToFile(job->dest);
}

static void RunCompareJob(CompareJob* job) {
    auto* c = job->c;
    if (len(job->dest)) {
        job->ok = ExportOverlay(job);
    } else if (job->pair >= 0) {
        float scale;
        job->result = RenderOverlay(c, job->pair, job->reg, job->opacity, job->rotation, scale);
    } else {
        job->ok = ScanPages(c);
    }
    for (auto* engine : c->engine) {
        engine->ReleaseTextExtractionThreadContext();
    }
    if (!uitask::Post(MkFunc0(FinishCompareJob, job), "ComparePdf")) {
        delete job;
    }
    AtomicIntDec(&gDangerousThreadCount);
}

static void StartCompareJob(CompareJob* job) {
    AtomicIntInc(&gDangerousThreadCount);
    ThreadHandle thread = StartThread(MkFunc0(RunCompareJob, job), StrL("ComparePdf"));
    if (!thread) {
        AtomicIntDec(&gDangerousThreadCount);
        FinishCompareJob(job);
        return;
    }
    SafeCloseThreadHandle(&thread);
}

void EndComparison(DisplayModel* dm) {
    auto* c = dm->comparison;
    if (c) {
        AtomicIntSet(&c->stopped, 1);
        c->view[0]->comparison = nullptr;
        c->view[1]->comparison = nullptr;
        c->Release();
    }
}

static PdfComparison* CurrentComparison(MainWindow* win) {
    auto* dm = win ? win->AsFixed() : nullptr;
    auto* c = dm ? dm->comparison : nullptr;
    if (!c || !SplitOther(win)) {
        return nullptr;
    }
    return c;
}

bool ShowingRevisionOverlay(MainWindow* win) {
    auto* c = CurrentComparison(win);
    return c && c->overlay;
}

static int PairOf(PdfComparison* c, int side, int page) {
    return page > 0 && page < len(c->map[side]) ? c->map[side][page] : -1;
}

static void SelectChange(PdfComparison* c, int index) {
    if (!len(c->changes)) {
        return;
    }
    c->aligning = -1;
    c->index = (index + len(c->changes)) % len(c->changes);
    auto& change = c->changes[c->index];
    auto pair = c->pairs[change.pair];
    c->syncing = true;
    for (int side = 0; side < 2; side++) {
        auto* dm = c->view[side];
        int page = pair.page[side];
        if (!page) {
            // Keep the surrounding page on the unmatched side as context.
            for (int i = change.pair - 1; i >= 0 && !page; i--) {
                page = c->pairs[i].page[side];
            }
            dm->GoToPage(std::max(page, 1), false);
            continue;
        }
        dm->GoToPage(page, false);
        RectF box = change.box[side];
        if (box.IsEmpty()) {
            box = change.box[1 - side];
        }
        if (!box.IsEmpty()) {
            Rect r = dm->CvtToScreen(page, box);
            Rect vp = dm->GetViewPort();
            if (r.dy < vp.dy && (r.y < 0 || r.y + r.dy > vp.dy)) {
                dm->ScrollYBy(r.y + (r.dy - vp.dy) / 2, false);
            }
            if (r.dx < vp.dx && (r.x < 0 || r.x + r.dx > vp.dx)) {
                dm->ScrollXBy(r.x + (r.dx - vp.dx) / 2);
            }
        }
    }
    c->syncing = false;
    Str label = fmt("%s %d / %d", Tr("Change"), c->index + 1, len(c->changes));
    if (!pair.page[0] || !pair.page[1]) {
        Str kind = pair.page[0] ? Tr("Deleted page") : Tr("Inserted page");
        label = fmt("%s   %s %d", label, kind, pair.page[0] + pair.page[1]);
    }
    CompareMessage(c->win, label, true);
    c->view[0]->RepaintDisplay();
}

void SyncComparison(DisplayModel* dm) {
    auto* c = dm ? dm->comparison : nullptr;
    if (!c || !c->ready || c->syncing || !c->Active() || dm->pendingRelayout || c->aligning >= 0) {
        return;
    }
    int side = dm == c->view[1];
    auto* other = c->view[1 - side];
    if (other->pendingRelayout || dm->totalViewPortSize.dx <= 0 || other->totalViewPortSize.dx <= 0) {
        return;
    }
    c->syncing = true;
    defer {
        c->syncing = false;
    };
    if (other->GetDisplayMode() != dm->GetDisplayMode() || other->pageColumns != dm->pageColumns ||
        other->automaticColumns != dm->automaticColumns) {
        other->SetPageLayout(dm->GetDisplayMode(), dm->pageColumns, dm->automaticColumns);
    }
    if (other->GetZoomVirtual() != dm->GetZoomVirtual()) {
        other->SetZoomVirtual(dm->GetZoomVirtual(), nullptr);
    }
    ScrollState state = dm->GetScrollState();
    int idx = PairOf(c, side, state.page);
    if (idx < 0 || !c->pairs[idx].page[1 - side]) {
        return;
    }
    int page = c->pairs[idx].page[1 - side];
    RectF a = dm->PageMediaBox(state.page);
    RectF b = other->PageMediaBox(page);
    if (state.x >= 0 && a.dx > 0) {
        state.x = b.x + (state.x - a.x) * b.dx / a.dx;
    }
    if (state.y >= 0 && a.dy > 0) {
        state.y = b.y + (state.y - a.y) * b.dy / a.dy;
    }
    state.page = page;
    state.loc = {};
    if (!(other->GetScrollState() == state)) {
        other->SetScrollState(state);
    }
}

bool CanCompareCommand(MainWindow* win, int cmdId) {
    if (!win || win->IsFullScreenOrPresentation() || !win->AsFixed() || !IsPdfDoc(win->CurrentTab())) {
        return false;
    }
    auto* c = CurrentComparison(win);
    if (cmdId == CmdCompareWithFile) {
        return SettingsUseTabs() && CanAccessDisk() && win->AsFixed()->CanSplit();
    }
    if (cmdId == CmdComparePdfs || cmdId == CmdRevisionOverlay) {
        auto* peer = SplitPeer(win);
        return peer ? IsPdfDoc(peer) : CanSplitCommand(win, CmdSplitWithNextTab, true);
    }
    if (cmdId == CmdCloseComparison) {
        return c != nullptr;
    }
    if (!c || !c->ready) {
        return false;
    }
    if (cmdId == CmdNextPdfChange || cmdId == CmdPrevPdfChange) {
        return len(c->changes) > 0;
    }
    if (cmdId == CmdSaveOverlay) {
        return !c->saving && HasPermission(Perm::DiskAccess | Perm::CopySelection) &&
               (gDisableDocumentRestrictions || (c->engine[0]->allowsCopyingText && c->engine[1]->allowsCopyingText));
    }
    if (cmdId == CmdIncreaseOverlayOpacity) {
        return c->opacity < 100;
    }
    if (cmdId == CmdDecreaseOverlayOpacity) {
        return c->opacity > 10;
    }
    return true;
}

static void BeginComparison(MainWindow* win, bool overlay) {
    auto* dm = win->AsFixed();
    auto* other = SplitOther(win);
    EndComparison(dm);
    auto* c = new PdfComparison();
    c->win = win;
    c->windowId = win->lifetimeId;
    c->view[0] = dm->splitSecond ? other : dm;
    c->view[1] = dm->splitSecond ? dm : other;
    for (int i = 0; i < 2; i++) {
        c->view[i]->comparison = c;
        c->engine[i] = c->view[i]->GetEngine();
        c->engine[i]->AddRef();
    }
    c->overlay = overlay;
    CompareMessage(win, Tr("Comparing PDFs..."));
    StartCompareJob(new CompareJob(c));
}

static void AlignmentPrompt(PdfComparison* c) {
    Str prompts[] = {Tr("Click the first point in the original"), Tr("Click the matching point in the revision"),
                     Tr("Click a second point in the original"), Tr("Click the second point in the revision")};
    CompareMessage(c->win, prompts[c->aligning]);
}

bool AlignComparisonClick(MainWindow* win, DisplayModel* dm, Point pt) {
    auto* c = CurrentComparison(win);
    if (!c || c->aligning < 0) {
        return false;
    }
    int side = c->aligning % 2;
    int page = dm->GetPageNoByPoint(pt);
    int pair = PairOf(c, side, page);
    if (dm != c->view[side] || pair < 0 || !c->pairs[pair].page[1 - side] || (c->aligning && pair != c->alignPair)) {
        AlignmentPrompt(c);
        return true;
    }
    c->alignPair = pair;
    PointF point = dm->CvtFromScreen(pt, page);
    RectF box = dm->PageMediaBox(page);
    point.x -= box.x;
    point.y -= box.y;
    c->anchors[c->aligning++] = point;
    if (c->aligning < 4) {
        AlignmentPrompt(c);
    } else {
        auto* p = c->anchors;
        float dx = p[2].x - p[0].x, dy = p[2].y - p[0].y;
        float ux = p[3].x - p[1].x, uy = p[3].y - p[1].y;
        float size = dx * dx + dy * dy;
        if (size < 16 || ux * ux + uy * uy < 16) {
            c->aligning = 0;
            CompareMessage(win, Tr("Points too close. Start again in the original."));
            return true;
        }
        Registration r;
        r.a = (dx * ux + dy * uy) / size;
        r.b = (dx * uy - dy * ux) / size;
        r.tx = p[1].x - r.a * p[0].x + r.b * p[0].y;
        r.ty = p[1].y - r.b * p[0].x - r.a * p[0].y;
        r.aligned = true;
        c->reg = r;
        c->aligning = -1;
        c->overlay = true;
        c->ClearPreview();
        CompareMessage(win, Tr("Revisions aligned"));
    }
    dm->RepaintDisplay();
    return true;
}

struct ComparisonLoad {
    MainWindow* win;
    u64 windowId;
    u64 sourceId;
    Str path;
    ~ComparisonLoad() { str::Free(path); }
};

static void ComparePickedTab(WindowTab* next, u64 sourceId) {
    auto* win = next->win;
    if (next->lifetimeId == sourceId) {
        CompareMessage(win, Tr("Choose another PDF to compare"));
        return;
    }
    next->pendingSplitSource = sourceId;
    next->pendingCompareCommand = CmdComparePdfs;
    if (!IsCurrentTab(win, next)) {
        SelectTabInWindow(next);
    }
    if (IsWindowTabValid(next) && next->ctrl) {
        FinishPendingSplit(next);
    }
}

#if defined(SUMATRA_NG)
static void ComparisonLoaded(ComparisonLoad* load, bool ok) {
#else
static void ComparisonLoaded(ComparisonLoad* load, LoadResult result) {
    bool ok = result == LoadResult::Loaded;
#endif
    AutoDelete del(load);
    auto* win = load->win;
    if (!ok || !IsMainWindowValidAndNotClosing(win) || win->lifetimeId != load->windowId) {
        return;
    }
    auto* tab = win->CurrentTab();
    if (tab && tab->AsFixed() && IsPdfDoc(tab) && path::IsSame(tab->filePath, load->path)) {
        ComparePickedTab(tab, load->sourceId);
    }
}

void CompareWithPdfPath(MainWindow* win, Str filePath) {
    if (!IsMainWindowValidAndNotClosing(win) || !len(filePath) || !CanCompareCommand(win, CmdCompareWithFile)) {
        return;
    }
    u64 source = win->CurrentTab()->lifetimeId;
    for (auto* tab : win->Tabs()) {
        if (len(tab->filePath) && path::IsSame(tab->filePath, filePath)) {
            ComparePickedTab(tab, source);
            return;
        }
    }
    auto* load = new ComparisonLoad{win, win->lifetimeId, source, str::Dup(filePath)};
#if defined(SUMATRA_NG)
    StartLoadDocument(win, filePath, LoadPrefs::Save, LoadReuse::NewTab, MkFunc1(ComparisonLoaded, load));
#else
    LoadArgs args(filePath, win);
    args.onFinished = MkFunc1<ComparisonLoad, LoadResult>(ComparisonLoaded, load);
    StartLoadDocument(&args);
#endif
}

void CompareCommand(MainWindow* win, int cmdId) {
    if (!CanCompareCommand(win, cmdId)) {
        return;
    }
    auto* c = CurrentComparison(win);
    if (cmdId == CmdCompareWithFile) {
        PromptComparePdf(win);
        return;
    }
    if (cmdId == CmdComparePdfs || (cmdId == CmdRevisionOverlay && !c)) {
        if (!SplitPeer(win)) {
            SplitCommand(win, CmdSplitWithNextTab, cmdId);
            return;
        }
        BeginComparison(win, cmdId == CmdRevisionOverlay);
        return;
    }
    if (!c) {
        return;
    }
    switch (cmdId) {
        case CmdCloseComparison:
            RemoveNotificationsForGroup(win, kCompareMessage);
            EndComparison(win->AsFixed());
            SplitCommand(win, CmdCloseSplitView);
            return;
        case CmdNextPdfChange:
        case CmdPrevPdfChange:
            SelectChange(c, c->index + (cmdId == CmdNextPdfChange ? 1 : -1));
            return;
        case CmdRevisionOverlay:
            c->aligning = -1;
            c->overlay = !c->overlay;
            if (c->overlay) {
                CompareMessage(win, Tr("Revision overlay in first pane: red removed, blue added"));
            }
            break;
        case CmdAlignOverlay:
            c->aligning = c->aligning < 0 ? 0 : -1;
            if (c->aligning >= 0) {
                AlignmentPrompt(c);
            }
            break;
        case CmdResetOverlay:
            c->reg = {};
            c->aligning = -1;
            c->ClearPreview();
            break;
        case CmdDecreaseOverlayOpacity:
        case CmdIncreaseOverlayOpacity:
            c->opacity += cmdId == CmdDecreaseOverlayOpacity ? -10 : 10;
            c->overlay = true;
            c->ClearPreview();
            CompareMessage(win, RtlPercentagesTemp(fmt(Tr("Overlay opacity: %d%%").s, c->opacity)));
            break;
        case CmdSaveOverlay:
            PromptSaveOverlay(win);
            return;
    }
    win->AsFixed()->RepaintDisplay();
}

void SaveComparisonOverlay(MainWindow* win, Str path) {
    auto* c = CurrentComparison(win);
    if (!c || !len(path) || !CanCompareCommand(win, CmdSaveOverlay)) {
        return;
    }
    if (path::IsSame(path, c->engine[0]->FilePath()) || path::IsSame(path, c->engine[1]->FilePath())) {
        ShowWarningNotification(win, Tr("Choose a different file for the overlay"), kNotif5SecsTimeOut);
        return;
    }
    c->saving = true;
    auto* job = new CompareJob(c);
    job->dest = str::Dup(path);
    CompareMessage(win, Tr("Saving revision overlay..."));
    StartCompareJob(job);
}

void GetComparisonPaint(MainWindow* win, DisplayModel* dm, ComparePaint& paint) {
    auto* c = dm->comparison;
    if (!c || !c->ready || win->IsFullScreenOrPresentation() || !SplitPeer(win)) {
        return;
    }
    int side = dm == c->view[1];
    Color col = side ? MkRgb(25, 105, 240) : MkRgb(228, 47, 45);
    if (c->overlay && !side && c->aligning < 0) {
        int page = dm->CurrentPageNo();
        int pair = PairOf(c, 0, page);
        if (pair < 0) {
            return;
        }
        int rotation = dm->GetRotation();
        if (c->previewPair == pair && c->previewRotation == rotation) {
            paint.overlay = c->preview;
            paint.bounds = dm->CvtToScreen(page, dm->PageMediaBox(page));
        } else if (!c->rendering) {
            c->rendering = true;
            auto* job = new CompareJob(c);
            job->pair = pair;
            job->rotation = rotation;
            StartCompareJob(job);
        }
        return;
    }
    if (c->aligning >= 0) {
        for (int i = side; i < c->aligning; i += 2) {
            int page = c->pairs[c->alignPair].page[side];
            PointF pt = c->anchors[i];
            RectF box = dm->PageMediaBox(page);
            Point p = dm->CvtToScreen(page, PointF(pt.x + box.x, pt.y + box.y));
            VecAppend(paint.marks, CompareMark{Rect(p.x - 5, p.y - 5, 11, 11), col, true});
        }
        return;
    }
    Rect viewport(Point(), dm->GetViewPort().Size());
    for (int i = 0; i < len(c->changes); i++) {
        auto& change = c->changes[i];
        int page = c->pairs[change.pair].page[side];
        if (!page || change.box[side].IsEmpty() || !dm->PageVisible(page)) {
            continue;
        }
        Rect r = dm->CvtToScreen(page, change.box[side]);
        if (!r.Intersect(viewport).IsEmpty()) {
            VecAppend(paint.marks, CompareMark{r, col, i == c->index});
        }
    }
}

TempStr ComparisonStatusTemp(MainWindow* win) {
    auto* c = CurrentComparison(win);
    if (!c) {
        return StrL("closed");
    }
    if (!c->ready) {
        return StrL("busy");
    }
    PagePair pair;
    if (c->index >= 0) {
        pair = c->pairs[c->changes[c->index].pair];
    }
    return fmt("changes=%d index=%d before=%d after=%d overlay=%d opacity=%d aligned=%d preview=%d saving=%d",
               len(c->changes), c->index + 1, pair.page[0], pair.page[1], (int)c->overlay, c->opacity,
               (int)c->reg.aligned, (int)(c->preview != nullptr), (int)c->saving);
}
