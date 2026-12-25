/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
#include "base/Base.h"

#include "SmartMargins.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

static const RectF kMedia(0, 0, 600, 800);

static TextLine MakeLine(float top, float bottom, u32 key) {
    TextLine l;
    l.top = top;
    l.bottom = bottom;
    l.key = key;
    return l;
}

// 40 lines of body text, 12pt high with 2pt between them, from y=60
static void AddBody(Vec<TextLine>& lines, int n = 40) {
    for (int i = 0; i < n; i++) {
        float top = 60.0f + i * 14.0f;
        VecAppend(lines, MakeLine(top, top + 12.0f, 100u + (u32)i));
    }
}

static void TestLinesFromCodepoints() {
    // "Ab" and "ab" on two lines, a space between, "12" below: a word and its
    // lower-case twin get the same key, digits alone are a page number
    const char* text = "Ab ab\n12";
    Rect coords[8];
    for (int i = 0; i < 8; i++) {
        coords[i] = Rect(i * 10, 0, 8, 10);
    }
    coords[2] = Rect(20, 0, 0, 0); // space
    coords[5] = Rect(50, 0, 0, 0); // newline
    coords[6] = Rect(0, 100, 8, 10);
    coords[7] = Rect(10, 100, 8, 10);
    Vec<TextLine> lines;
    LinesFromCodepoints(Str(text), 8, coords, lines);
    utassert(len(lines) == 2);
    utassert(lines[0].top < lines[1].top);
    utassert(lines[0].key != 0);
    utassert(lines[1].key == kPageNumberKey);

    Vec<TextLine> upper, lower;
    Rect c2[2] = {Rect(0, 0, 8, 10), Rect(10, 0, 8, 10)};
    LinesFromCodepoints(Str("AB"), 2, c2, upper);
    LinesFromCodepoints(Str("ab"), 2, c2, lower);
    utassert(len(upper) == 1 && len(lower) == 1);
    utassert(upper[0].key != 0 && upper[0].key == lower[0].key);

    // no text, nothing
    Vec<TextLine> none;
    LinesFromCodepoints(Str(), 0, nullptr, none);
    utassert(len(none) == 0);
}

// Boxes that overlap only once their lines are complete, and a space with a box of its own
static void TestJoinOverlappingLines() {
    // a URL and, beside it, a two-line notice that starts higher and ends lower
    const char* text = "ab\ncd\nef gh";
    Rect coords[11];
    coords[0] = Rect(0, 100, 8, 10); // body
    coords[1] = Rect(10, 100, 8, 10);
    coords[3] = Rect(100, 700, 8, 8); // notice, first line
    coords[4] = Rect(110, 700, 8, 8);
    coords[6] = Rect(100, 710, 8, 8); // notice, second line
    coords[7] = Rect(110, 710, 8, 8);
    coords[9] = Rect(0, 704, 8, 10); // URL: overlaps both, joins the first
    coords[10] = Rect(10, 704, 8, 10);
    Vec<TextLine> lines;
    LinesFromCodepoints(Str(text), 11, coords, lines);
    utassert(len(lines) == 2);
    utassert(lines[1].top == 700.0f && lines[1].bottom == 718.0f);
    utassert(lines[1].key != 0 && lines[1].nLetters == 6);

    // the same footer on another page has the same key, other wording doesn't
    Vec<TextLine> again, other;
    LinesFromCodepoints(Str(text), 11, coords, again);
    LinesFromCodepoints(Str("ab\ncd\nxy gh"), 11, coords, other);
    utassert(again[1].key == lines[1].key);
    utassert(len(other) == 2 && other[1].key != lines[1].key);

    // a space (also a no-break one) with a box is not a line below the footer
    Rect c2[4] = {Rect(0, 700, 8, 10), Rect(10, 700, 8, 10), Rect(0, 750, 1, 1), Rect(0, 760, 1, 1)};
    Vec<TextLine> stray;
    LinesFromCodepoints(Str("ab \xC2\xA0"), 4, c2, stray);
    utassert(len(stray) == 1);
}

static void TestBodyLineGap() {
    Vec<TextLine> few;
    AddBody(few, 2);
    utassert(BodyLineGap(few) == 0.0f);
    Vec<TextLine> lines;
    AddBody(lines);
    float gap = BodyLineGap(lines);
    utassert(gap > 1.9f && gap < 2.1f);
}

// a page with a header line at y 20..30 (when withHeader), body and a footer
// page number at y 760..770 (when withFooter)
static void MakePage(Vec<TextLine>& lines, bool withHeader, bool withFooter, u32 headerKey) {
    if (withHeader) {
        VecAppend(lines, MakeLine(20, 30, headerKey));
    }
    AddBody(lines, 40);
    if (withFooter) {
        VecAppend(lines, MakeLine(760, 770, kPageNumberKey));
    }
}

static void TestDetectBands() {
    // a header on 4 of 6 pages, a page number on all of them
    Vec<Vec<TextLine>*> pages;
    Vec<RectF> medias;
    Vec<TextLine> pg[6];
    for (int i = 0; i < 6; i++) {
        MakePage(pg[i], i < 4, true, 7);
        VecAppend(pages, &pg[i]);
        VecAppend(medias, kMedia);
    }
    float top = -1, bottom = -1;
    DetectRunningBands(pages, medias, &top, &bottom);
    utassert(top == 30.0f);
    utassert(bottom == 40.0f);

    // a header on only 2 of 6 pages is not a band; the footer still is
    Vec<TextLine> pg2[6];
    Vec<Vec<TextLine>*> pages2;
    for (int i = 0; i < 6; i++) {
        MakePage(pg2[i], i < 2, true, 7);
        VecAppend(pages2, &pg2[i]);
    }
    DetectRunningBands(pages2, medias, &top, &bottom);
    utassert(top == 0.0f);
    utassert(bottom == 40.0f);

    // a section title that reads differently on every page but sits at the same height
    Vec<TextLine> pg3[6];
    Vec<Vec<TextLine>*> pages3;
    for (int i = 0; i < 6; i++) {
        MakePage(pg3[i], true, false, 1000u + (u32)i);
        VecAppend(pages3, &pg3[i]);
    }
    DetectRunningBands(pages3, medias, &top, &bottom);
    utassert(top == 30.0f);
    utassert(bottom == 0.0f);

    // a big heading at the top is not a running header: too tall
    Vec<TextLine> pg4[6];
    Vec<Vec<TextLine>*> pages4;
    for (int i = 0; i < 6; i++) {
        VecAppend(pg4[i], MakeLine(20, 80, 5));
        for (int j = 0; j < 30; j++) {
            float t = 120.0f + j * 14.0f;
            VecAppend(pg4[i], MakeLine(t, t + 12.0f, 100u + (u32)j));
        }
        VecAppend(pages4, &pg4[i]);
    }
    DetectRunningBands(pages4, medias, &top, &bottom);
    utassert(top == 0.0f && bottom == 0.0f);

    // too few pages: one page proves nothing
    Vec<Vec<TextLine>*> one;
    Vec<RectF> oneMedia;
    VecAppend(one, &pg[0]);
    VecAppend(oneMedia, kMedia);
    DetectRunningBands(one, oneMedia, &top, &bottom);
    utassert(top == 0.0f && bottom == 0.0f);

    // pages with too little text are skipped, so they never reach the quorum
    Vec<TextLine> thin[6];
    Vec<Vec<TextLine>*> thinPages;
    for (int i = 0; i < 6; i++) {
        VecAppend(thin[i], MakeLine(20, 30, 7));
        VecAppend(thin[i], MakeLine(400, 412, 8));
        VecAppend(thinPages, &thin[i]);
    }
    DetectRunningBands(thinPages, medias, &top, &bottom);
    utassert(top == 0.0f && bottom == 0.0f);
}

static bool GapAlwaysClear(void*, float, float) {
    return true;
}

static bool GapHasFigure(void*, float, float) {
    return false;
}

static void TestLoneEdgeLine() {
    // a caption under a figure stands off from the text lines like a footer
    // does, but something is drawn in the gap
    {
        Vec<TextLine> cap;
        AddBody(cap, 20);
        VecAppend(cap, MakeLine(770, 778, 9));
        utassert(IsLoneEdgeLine(cap, len(cap) - 1, true, kMedia, GapAlwaysClear, nullptr));
        utassert(!IsLoneEdgeLine(cap, len(cap) - 1, true, kMedia, GapHasFigure, nullptr));
        // the same for a heading above a figure at the top of the page
        Vec<TextLine> head;
        VecAppend(head, MakeLine(30, 38, 9));
        for (int j = 0; j < 20; j++) {
            float t = 120.0f + j * 14.0f;
            VecAppend(head, MakeLine(t, t + 12.0f, 100u + (u32)j));
        }
        utassert(IsLoneEdgeLine(head, 0, false, kMedia, GapAlwaysClear, nullptr));
        utassert(!IsLoneEdgeLine(head, 0, false, kMedia, GapHasFigure, nullptr));
    }
    // a URL by itself under the body
    Vec<TextLine> url;
    AddBody(url, 20);
    VecAppend(url, MakeLine(770, 778, 9));
    int n = len(url);
    utassert(IsLoneEdgeLine(url, n - 1, true, kMedia));
    utassert(!IsLoneEdgeLine(url, 0, false, kMedia));
    utassert(!IsLoneEdgeLine(url, n - 2, true, kMedia)); // not the edge line
    utassert(!IsLoneEdgeLine(url, -1, true, kMedia));

    // a last body line with ordinary spacing is not one
    Vec<TextLine> plain;
    AddBody(plain, 20);
    utassert(!IsLoneEdgeLine(plain, len(plain) - 1, true, kMedia));

    // a big heading by itself at the top: too tall
    Vec<TextLine> heading;
    VecAppend(heading, MakeLine(30, 90, 5));
    for (int j = 0; j < 20; j++) {
        float t = 140.0f + j * 14.0f;
        VecAppend(heading, MakeLine(t, t + 12.0f, 100u + (u32)j));
    }
    utassert(!IsLoneEdgeLine(heading, 0, false, kMedia));

    // a line far from the edge is not an edge line
    Vec<TextLine> mid;
    AddBody(mid, 10);
    VecAppend(mid, MakeLine(500, 508, 9));
    utassert(!IsLoneEdgeLine(mid, len(mid) - 1, true, kMedia));
}

static void TestRepeatedEdgeLines() {
    // 8 pages: a footer repeating on 3 of them (a quarter is enough), a
    // different line at the same height on one
    Vec<TextLine> all;
    Vec<int> starts;
    for (int p = 0; p < 8; p++) {
        VecAppend(starts, len(all));
        AddBody(all, 5);
        if (p < 3) {
            VecAppend(all, MakeLine(700, 708, 4242));
        } else if (p == 3) {
            VecAppend(all, MakeLine(700, 708, 99));
        }
    }
    VecAppend(starts, len(all));
    Vec<RepeatedLine> bottom;
    FindRepeatedEdgeLines(all, starts, true, bottom);
    // (the plain pages' last body line repeats too, which is fine)
    bool has4242 = false;
    bool has99 = false;
    for (int i = 0; i < len(bottom); i++) {
        has4242 = has4242 || (bottom[i].key == 4242 && bottom[i].top == 700.0f);
        has99 = has99 || bottom[i].key == 99;
    }
    utassert(has4242 && !has99);
    Vec<RepeatedLine> top;
    FindRepeatedEdgeLines(all, starts, false, top);
    // the first lines of every page are the same at the same height here; only
    // the 3 nearest the edge are candidates
    utassert(len(top) == 3);
    for (int i = 0; i < len(top); i++) {
        utassert(top[i].key == 100u + (u32)i);
    }

    Vec<TextLine> one;
    Vec<int> st1;
    VecAppend(st1, 0);
    AddBody(one, 5);
    VecAppend(st1, len(one));
    Vec<RepeatedLine> r1;
    FindRepeatedEdgeLines(one, st1, true, r1);
    utassert(len(r1) == 0); // a single page: needs at least two
}

static void TestClassify() {
    Vec<RepeatedLine> noRep;
    int first, last;
    bool hasH, hasF;

    // header + body + footer page, with the document-wide bands
    Vec<TextLine> page;
    MakePage(page, true, true, 7);
    utassert(ClassifyPageLines(page, kMedia, 30, 40, noRep, noRep, &first, &last, &hasH, &hasF));
    utassert(hasH && hasF);
    utassert(first == 1 && last == len(page) - 2);

    // a page without a header: nothing above the first line is touched
    Vec<TextLine> noHeader;
    MakePage(noHeader, false, true, 7);
    utassert(ClassifyPageLines(noHeader, kMedia, 30, 40, noRep, noRep, &first, &last, &hasH, &hasF));
    utassert(!hasH && hasF);
    utassert(first == 0);

    // no bands at all, a lone URL under the body
    Vec<TextLine> url;
    AddBody(url, 20);
    VecAppend(url, MakeLine(770, 778, 9));
    utassert(ClassifyPageLines(url, kMedia, 0, 0, noRep, noRep, &first, &last, &hasH, &hasF));
    utassert(!hasH && hasF && last == len(url) - 2);

    // a repeated footer without a gap above it
    Vec<TextLine> rep;
    AddBody(rep, 20);
    VecAppend(rep, MakeLine(VecLast(rep).bottom + 2, VecLast(rep).bottom + 14, 4242));
    Vec<RepeatedLine> repBottom;
    VecAppend(repBottom, RepeatedLine{4242, VecLast(rep).top});
    utassert(ClassifyPageLines(rep, kMedia, 0, 0, noRep, repBottom, &first, &last, &hasH, &hasF));
    utassert(hasF && last == len(rep) - 2);

    // a two-line footer: a URL above a copyright notice
    Vec<TextLine> two;
    AddBody(two, 20);
    float footerTop = VecLast(two).bottom + 2;
    VecAppend(two, MakeLine(footerTop, footerTop + 12, 4242));
    VecAppend(two, MakeLine(footerTop + 14, footerTop + 26, 4343));
    Vec<RepeatedLine> repTwo;
    VecAppend(repTwo, RepeatedLine{4343, footerTop + 14});
    VecAppend(repTwo, RepeatedLine{4242, footerTop});
    utassert(ClassifyPageLines(two, kMedia, 0, 0, noRep, repTwo, &first, &last, &hasH, &hasF));
    utassert(!hasH && hasF && last == len(two) - 3);

    // lines are only cut from the edge inwards
    Vec<RepeatedLine> repInner;
    VecAppend(repInner, RepeatedLine{4242, footerTop});
    utassert(ClassifyPageLines(two, kMedia, 0, 0, noRep, repInner, &first, &last, &hasH, &hasF));
    utassert(!hasF && last == len(two) - 1);

    // a page whose every line repeats keeps a body, and loses at most 3 lines per edge
    Vec<TextLine> form;
    AddBody(form, 20);
    Vec<RepeatedLine> repAll;
    for (int i = 0; i < len(form); i++) {
        VecAppend(repAll, RepeatedLine{form[i].key, form[i].top});
    }
    utassert(ClassifyPageLines(form, kMedia, 0, 0, repAll, repAll, &first, &last, &hasH, &hasF));
    utassert(first == 3 && last == len(form) - 4);
    Vec<TextLine> tiny;
    AddBody(tiny, 2);
    utassert(ClassifyPageLines(tiny, kMedia, 0, 0, repAll, repAll, &first, &last, &hasH, &hasF));
    utassert(first == last);

    // a page of nothing but header and footer, or a single line, is left alone
    Vec<TextLine> only;
    VecAppend(only, MakeLine(20, 30, 7));
    VecAppend(only, MakeLine(760, 770, kPageNumberKey));
    utassert(!ClassifyPageLines(only, kMedia, 30, 40, noRep, noRep, &first, &last, &hasH, &hasF));
    Vec<TextLine> single;
    VecAppend(single, MakeLine(100, 112, 7));
    utassert(!ClassifyPageLines(single, kMedia, 0, 0, noRep, noRep, &first, &last, &hasH, &hasF));
}

void SmartMargins_UnitTests() {
    TestLinesFromCodepoints();
    TestJoinOverlappingLines();
    TestBodyLineGap();
    TestDetectBands();
    TestLoneEdgeLine();
    TestRepeatedEdgeLines();
    TestClassify();
}
