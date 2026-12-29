/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "DocController.h"
#include "gui/UIModels.h"
#include "EngineBase.h"
#include "FilterUtil.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"

// Fetch page text for search. When abortSearch is set, the caller should stop
// immediately (search was cancelled while engine locks were contended).
static Str GetSearchPageText(EngineBase* engine, int pageNo, int& lenOut, const ProgressUpdateCb& progressCb,
                             bool& abortSearch) {
    abortSearch = false;
    if (engine->TryGetTextForPage(pageNo, &lenOut) || !WasCanceled(progressCb)) {
        return engine->GetTextForPage(pageNo, &lenOut);
    }
    abortSearch = true;
    lenOut = 0;
    return {};
}

// (char)c would make e.g. U+4E09 a tab
static bool IsWsCodepoint(int c) {
    return c >= 0 && c < 0x80 && str::IsWs((char)c);
}

static void SkipWhitespace(Str text, int textLen, int& idx, int& byteIdx) {
    while (idx < textLen) {
        int nextByte = byteIdx;
        int c = Utf8CodepointNext(text, nextByte);
        if (!IsWsCodepoint(c)) {
            break;
        }
        byteIdx = nextByte;
        idx++;
    }
}
// ignore spaces between CJK glyphs but not between Latin, Greek, Cyrillic, etc. letters
// cf. https://code.google.com/archive/p/sumatrapdf/issues/959
#define isnoncjkwordchar(c) (isWordChar(c) && (unsigned short)(c) < 0x2E80)

static void markAllPagesNonSkip(Vec<bool>& pagesToSkip) {
    for (int i = 0; i < len(pagesToSkip); i++) {
        pagesToSkip[i] = false;
    }
}
TextSearch::TextSearch(EngineBase* engine) : TextSelection(engine) {
    nPages = engine->PageCount();
    VecResize(pagesToSkip, nPages);
}

TextSearch::~TextSearch() {
    Clear();
}

void TextSearch::Clear() {
    VecReset(wildcardPattern);
    VecReset(wildcardEnds);
    findText = {};
    anchor = {};
    str::FreePtr(&lastText);
    findTextLen = 0;
    anchorLen = 0;
    Reset();
}

void TextSearch::Reset() {
    SetPageText(0, {}, 0);
    TextSelection::Reset();
}

int TextSearch::GetCurrentPageNo() const {
    return findPage;
}

void TextSearch::SetText(Str text) {
    // Single leading/trailing spaces request word boundaries; whole-word mode
    // requests both. Strip one space from each end for matching.
    bool newWordStart = matchWholeWord || (text && text.s[0] == ' ' && (text.len < 2 || text.s[1] != ' '));
    bool newWordEnd = matchWholeWord || (str::EndsWith(text, StrL(" ")) && !str::EndsWith(text, StrL("  ")));

    Str searchText = text;
    if (searchText && searchText.s[0] == ' ') {
        searchText = Str(searchText.s + 1, searchText.len - 1);
    }

    // don't reset anything if the search text and boundary flags haven't changed
    if (str::Eq(this->lastText, searchText) && this->matchWordStart == newWordStart &&
        this->matchWordEnd == newWordEnd) {
        return;
    }

    this->Clear();
    this->matchWordStart = newWordStart;
    this->matchWordEnd = newWordEnd;
    // Matching text and anchor borrow the saved query.
    this->lastText = str::Dup(searchText);
    searchText = this->lastText;
    this->findText = searchText;
    this->findTextLen = Utf8CodepointCount(this->findText);

    // extract anchor string (the first word or the first symbol) for faster searching
    int searchTextLen = findTextLen;
    int firstCharEndByte = 0;
    int firstChar = Utf8CodepointNext(searchText, firstCharEndByte);
    if (searchTextLen > 0 && isnoncjkwordchar(firstChar)) {
        int end = 1;
        int endByte = firstCharEndByte;
        while (end < searchTextLen) {
            int nextByte = endByte;
            int c = Utf8CodepointNext(searchText, nextByte);
            if (!isnoncjkwordchar(c)) {
                break;
            }
            endByte = nextByte;
            end++;
        }
        anchor = Str(searchText.s, endByte);
        anchorLen = end;
    }
    // Homoglyphs need the full matcher, so do not use them as anchors.
    else if (searchTextLen > 0 && firstChar != '-' && firstChar != '\'' && firstChar != '"') {
        anchor = Str(searchText.s, firstCharEndByte);
        anchorLen = 1;
    }

    if (str::EndsWith(this->findText, StrL(" "))) {
        this->findText.len--;
        this->findTextLen--;
    }

    if (wildcards) {
        ParseWildcards();
    }
    markAllPagesNonSkip(pagesToSkip);
}

void TextSearch::SetMatchCase(bool newMatchCase) {
    if (matchCase == newMatchCase) {
        return;
    }
    this->matchCase = newMatchCase;
    VecClear(wildcardEnds);

    markAllPagesNonSkip(pagesToSkip);
}

void TextSearch::SetWildcards(bool enabled) {
    if (wildcards != enabled) {
        wildcards = enabled;
        Clear();
        markAllPagesNonSkip(pagesToSkip);
    }
}

void TextSearch::SetMatchWholeWord(bool newMatchWholeWord) {
    if (matchWholeWord == newMatchWholeWord) {
        return;
    }
    this->matchWholeWord = newMatchWholeWord;
    // matchWordStart/matchWordEnd are recomputed from matchWholeWord on the next
    // SetText() (the re-search after a toggle always calls it), so we only need
    // to invalidate the per-page skip cache here, like SetMatchCase().
    markAllPagesNonSkip(pagesToSkip);
}

bool TextSearch::PageAllowed(int pageNo) const {
    if (pageNo < 1 || pageNo > nPages) {
        return false;
    }
    return len(pageAllowed) == 0 || (pageNo <= len(pageAllowed) && pageAllowed[pageNo - 1]);
}

int TextSearch::RestrictPage(Direction direction) const {
    bool first = direction == Direction::Forward;
    int n = std::min(len(pageAllowed), nPages);
    for (int i = 0; i < n; i++) {
        int idx = first ? i : n - i - 1;
        if (pageAllowed[idx]) {
            return idx + 1;
        }
    }
    return first ? 1 : nPages;
}

int TextSearch::RestrictFirst() const {
    return RestrictPage(Direction::Forward);
}

int TextSearch::RestrictLast() const {
    return RestrictPage(Direction::Backward);
}

void TextSearch::SetAllowedPages(const Vec<bool>& allowed) {
    pageAllowed = allowed;
    markAllPagesNonSkip(pagesToSkip);
}

void TextSearch::SetDirection(TextSearch::Direction direction) {
    bool fwd = TextSearch::Direction::Forward == direction;
    if (fwd == forward) {
        return;
    }
    forward = fwd;
    if (len(wildcardPattern) && startPage == findPage && endPage == findPage && startGlyph >= 0) {
        // The matched glyph range can be longer or shorter than the pattern.
        findIndex = fwd ? endGlyph : startGlyph;
        return;
    }
    if (findText) {
        int n = findTextLen;
        if (fwd) {
            findIndex += n;
        } else {
            findIndex -= n;
        }
    }
}

void TextSearch::SetLastResult(TextSelection* sel) {
    CopySelection(sel);

    // Selecting a result in the floating window must preserve the typed pattern.
    if (sel != this || !wildcards) {
        TempStr selection = ExtractTextTemp(StrL(" "));
        selection.len -= str::NormalizeWSInPlace(selection);
        SetText(selection);
    }

    ResumeAfterSelection();
}

void TextSearch::ResumeAfterSelection() {
    findPage = std::max(startPage, endPage);
    findIndex = (findPage == endPage ? endGlyph : startGlyph);
    int textLen = 0;
    Str text = engine->GetTextForPage(findPage, &textLen);
    SetPageText(findPage, text, textLen);
    forward = true;
}

// Match folded characters, including German sharp s (U+00DF) as "ss" (#933).
// Report codepoints and bytes consumed on each side.
static bool MatchSearchUnit(Str h, int hLen, int hIdx, int hByteIdx, Str n, int nLen, int nIdx, int nByteIdx, int& hAdv,
                            int& nAdv, int& hByteAdv, int& nByteAdv) {
    hAdv = nAdv = hByteAdv = nByteAdv = 0;
    if (hIdx >= hLen || nIdx >= nLen) {
        return false;
    }
    int hNextByte = hByteIdx;
    int hc = FoldCaseForSearch(Utf8CodepointNext(h, hNextByte));
    int nNextByte = nByteIdx;
    int nc = FoldCaseForSearch(Utf8CodepointNext(n, nNextByte));
    int hCount = 1, nCount = 1;
    constexpr int kSharpS = 0x00df;
    if (nc == kSharpS && hc == 's') {
        if (hIdx + 1 >= hLen || FoldCaseForSearch(Utf8CodepointNext(h, hNextByte)) != 's') {
            return false;
        }
        hCount = 2;
    } else if (hc == kSharpS && nc == 's') {
        if (nIdx + 1 >= nLen || FoldCaseForSearch(Utf8CodepointNext(n, nNextByte)) != 's') {
            return false;
        }
        nCount = 2;
    } else if (hc != nc) {
        return false;
    }

    hAdv = hCount;
    nAdv = nCount;
    hByteAdv = hNextByte - hByteIdx;
    nByteAdv = nNextByte - nByteIdx;
    return true;
}

static bool MatchesFoldedAt(Str text, int textLen, int idx, int byteIdx, Str needle, int needleLen, int limit) {
    int nIdx = 0;
    int nByteIdx = 0;
    while (nIdx < needleLen) {
        if (idx >= limit) {
            return false;
        }
        int hAdv, nAdv, hByteAdv, nByteAdv;
        if (!MatchSearchUnit(text, textLen, idx, byteIdx, needle, needleLen, nIdx, nByteIdx, hAdv, nAdv, hByteAdv,
                             nByteAdv)) {
            return false;
        }
        idx += hAdv;
        nIdx += nAdv;
        byteIdx += hByteAdv;
        nByteIdx += nByteAdv;
    }
    return true;
}

static bool StartsWithAtByte(Str text, int byteIdx, Str prefix) {
    return text && prefix && byteIdx >= 0 && byteIdx + prefix.len <= text.len &&
           memcmp(text.s + byteIdx, prefix.s, prefix.len) == 0;
}

void TextSearch::ResetByteIdx() const {
    byteIdxCp = 0;
    byteIdxByte = 0;
}

// pageText changes only here. The ByteIdxOf() cursor stays valid while the text
// is for the same page: fetching a page again gives the same text.
void TextSearch::SetPageText(int pageNo, Str text, int textLen) {
    if (pageNo != pageTextPageNo) {
        VecClear(wildcardEnds);
        ResetByteIdx();
    }
    pageTextPageNo = pageNo;
    pageText = text;
    pageTextLen = textLen;
}

// pageNo's text for searching, through SetPageText(); false if canceled
bool TextSearch::LoadPageText(int pageNo) {
    if (preparePage.IsValid() && PageAllowed(pageNo) && !WasCanceled(progressCb)) {
        preparePage.Call(pageNo);
    }
    bool abortSearch = false;
    int textLen = 0;
    Str text = GetSearchPageText(engine, pageNo, textLen, progressCb, abortSearch);
    SetPageText(pageNo, text, textLen);
    return !abortSearch;
}

// Byte offset of codepoint cp in pageText. Continues from the last lookup so a
// forward search walks each page once instead of rescanning from its start.
int TextSearch::ByteIdxOf(int cp) const {
    if (cp < byteIdxCp) {
        ResetByteIdx();
    }
    while (byteIdxCp < cp && byteIdxByte < pageText.len) {
        Utf8CodepointNext(pageText, byteIdxByte);
        byteIdxCp++;
    }
    return byteIdxByte;
}

// FoldCaseForSearch() of the codepoint at byteIdx; advances byteIdx.
// ASCII skips UTF-8 decoding and folds to lower case, as FoldCaseForSearch() does.
static int NextFolded(Str s, int& byteIdx) {
    if (byteIdx >= s.len) {
        return 0;
    }
    u8 b = (u8)s.s[byteIdx];
    if (b >= 0x80) {
        return FoldCaseForSearch(Utf8CodepointNext(s, byteIdx));
    }
    byteIdx++;
    return ('A' <= b && b <= 'Z') ? b + ('a' - 'A') : b;
}

int TextSearch::FindAnchor() const {
    if (len(pageText) == 0 || len(anchor) == 0) {
        return -1;
    }
    if (!forward &&
        (findIndex <= 0 || findIndex > pageTextLen || (matchCase && (anchorLen <= 0 || anchorLen > findIndex)))) {
        return -1;
    }
    int end = forward ? pageTextLen : findIndex;
    // Folded matches can consume fewer codepoints than the needle (ss / ß).
    int lastStart = matchCase ? end - anchorLen : end - 1;
    int result = -1;
    int start = forward ? findIndex : 0;
    int byteIdx = ByteIdxOf(start);
    // Reject on the first folded codepoint before the full match. Not for
    // s / ß: they match each other as "ss".
    int firstByte = 0;
    int first = NextFolded(anchor, firstByte);
    bool prefilter = !matchCase && first != 's' && first != 0x00df;
    for (int i = start; i <= lastStart; i++) {
        int nextByte = byteIdx;
        if (prefilter && NextFolded(pageText, nextByte) != first) {
            byteIdx = nextByte;
            continue;
        }
        bool matches = matchCase ? StartsWithAtByte(pageText, byteIdx, anchor)
                                 : MatchesFoldedAt(pageText, pageTextLen, i, byteIdx, anchor, anchorLen, end);
        if (matches) {
            if (forward) {
                return i;
            }
            result = i;
        }
        Utf8CodepointNext(pageText, byteIdx);
    }
    return result;
}

static bool InsideWordAtByte(Str text, int byteIdx) {
    int prevIdx = byteIdx;
    return isWordChar(Utf8CodepointPrev(text, prevIdx)) && isWordChar(Utf8CodepointAtByte(text, byteIdx));
}

enum {
    kAnyChar = -1,
    kStar = -2,
    kSpace = -3
};

void TextSearch::ParseWildcards() {
    // Keep literal queries on the normal fast path, including cross-page matches.
    if (!str::Contains(findText, StrL("*")) && !str::Contains(findText, StrL("?")) &&
        !str::Contains(findText, StrL("\\"))) {
        return;
    }
    int byte = 0;
    while (byte < len(findText)) {
        int c = Utf8CodepointNext(findText, byte);
        if (c == '\\' && byte < len(findText) && strchr("*?\\", findText.s[byte])) {
            c = Utf8CodepointNext(findText, byte);
        } else if (c == '*') {
            c = kStar;
        } else if (c == '?') {
            c = kAnyChar;
        } else if (IsWsCodepoint(c)) {
            c = kSpace;
        }
        if ((c == kStar || c == kSpace) && len(wildcardPattern) && wildcardPattern[len(wildcardPattern) - 1] == c) {
            continue;
        }
        VecAppend(wildcardPattern, c);
    }
}

// Compute the end of the longest match starting at each glyph. Walk the
// pattern backwards, reusing one row for each suffix. No recursive backtracking
// for patterns like *a*a*a*b. Both directions use the same non-overlapping hits.
bool TextSearch::MatchWildcards() {
    if (len(wildcardEnds)) {
        return true;
    }
    int n = pageTextLen;
    Vec<int> chars;
    VecResize(chars, n);
    VecResize(wildcardEnds, n + 1);
    int byte = 0;
    for (int i = 0; i < n; i++) {
        int c = Utf8CodepointNext(pageText, byte);
        chars[i] = matchCase ? c : FoldCaseForSearch(c);
    }
    for (int i = 0; i <= n; i++) {
        bool inside = i > 0 && i < n && isWordChar(chars[i - 1]) && isWordChar(chars[i]);
        wildcardEnds[i] = matchWordEnd && inside ? -1 : i;
    }
    for (int j = len(wildcardPattern) - 1; j >= 0; j--) {
        if (WasCanceled(progressCb)) {
            VecClear(wildcardEnds);
            return false;
        }
        int token = wildcardPattern[j];
        if (token == kStar) {
            // Zero characters, or one more character of this word.
            for (int i = n - 1; i >= 0; i--) {
                if (!IsWsCodepoint(chars[i])) {
                    wildcardEnds[i] = std::max(wildcardEnds[i], wildcardEnds[i + 1]);
                }
            }
        } else if (token == kSpace) {
            // A space in the query also matches a line break and indentation.
            int end = -1;
            int next = wildcardEnds[n];
            for (int i = n - 1; i >= 0; i--) {
                if (IsWsCodepoint(chars[i])) {
                    end = std::max(end, next);
                } else {
                    end = -1;
                }
                next = wildcardEnds[i];
                wildcardEnds[i] = end;
            }
            wildcardEnds[n] = -1;
        } else {
            if (token >= 0 && !matchCase) {
                token = FoldCaseForSearch(token);
            }
            for (int i = 0; i < n; i++) {
                bool matches = token == kAnyChar ? !IsWsCodepoint(chars[i]) : token == chars[i];
                wildcardEnds[i] = matches ? wildcardEnds[i + 1] : -1;
            }
            wildcardEnds[n] = -1;
        }
    }
    int next = 0;
    for (int i = 0; i < n; i++) {
        bool inside = i > 0 && isWordChar(chars[i - 1]) && isWordChar(chars[i]);
        if (i < next || wildcardEnds[i] <= i || (matchWordStart && inside)) {
            wildcardEnds[i] = -1;
        } else {
            next = wildcardEnds[i];
        }
    }
    return true;
}

// try to match "findText" from "start" with whitespace tolerance
// (ignore all whitespace except after alphanumeric characters)
TextSearch::PageAndOffset TextSearch::MatchEnd(int startOff) const {
    const PageAndOffset notFound = {-1, -1};
    int currentPage = findPage;
    Str currentPageText = pageText;
    int currentPageTextLen = pageTextLen;

    if (len(findText) == 0) {
        return notFound;
    }

    int matchIdx = 0;
    int matchByteIdx = 0;
    int endIdx = startOff;
    int endByteIdx = ByteIdxOf(endIdx);

    if (matchWordStart && startOff > 0 && InsideWordAtByte(pageText, endByteIdx)) {
        return notFound;
    }

    auto nextPage = [&]() {
        if (!PageAllowed(++currentPage)) {
            return false;
        }
        bool abortSearch = false;
        currentPageText = GetSearchPageText(engine, currentPage, currentPageTextLen, progressCb, abortSearch);
        if (abortSearch) {
            return false;
        }
        endIdx = endByteIdx = 0;
        return true;
    };

    while (matchIdx < findTextLen) {
        bool atPageEnd = endIdx >= currentPageTextLen;
        if (atPageEnd && currentPage >= nPages) {
            return notFound;
        }
        int endNextByteIdx = endByteIdx;
        int endCh = atPageEnd ? 0 : Utf8CodepointNext(currentPageText, endNextByteIdx);
        // Page boundaries count as whitespace.
        bool lookingAtWs = atPageEnd || IsWsCodepoint(endCh);
        bool isMatch = false;
        int matchAdv = 1;
        int endAdv = 1;
        int matchNextByteIdx = matchByteIdx;
        int matchCh = Utf8CodepointNext(findText, matchNextByteIdx);
        if (matchCase) {
            isMatch = matchCh == endCh;
        } else {
            isMatch = FoldCaseForSearch(matchCh) == FoldCaseForSearch(endCh);
            if (!isMatch && !atPageEnd) {
                int hAdv, nAdv, hByteAdv, nByteAdv;
                isMatch = MatchSearchUnit(currentPageText, currentPageTextLen, endIdx, endByteIdx, findText,
                                          findTextLen, matchIdx, matchByteIdx, hAdv, nAdv, hByteAdv, nByteAdv);
                if (isMatch) {
                    endAdv = hAdv;
                    matchAdv = nAdv;
                    endNextByteIdx = endByteIdx + hByteAdv;
                    matchNextByteIdx = matchByteIdx + nByteAdv;
                }
            }
        }
        bool sameWhitespace = IsWsCodepoint(matchCh) && lookingAtWs;
        // ASCII punctuation also matches typographic variants, in this direction only.
        bool samePunctuation = (matchCh == '-' && 0x2010 <= endCh && endCh <= 0x2014) ||
                               (matchCh == '\'' && 0x2018 <= endCh && endCh <= 0x201b) ||
                               (matchCh == '"' && 0x201c <= endCh && endCh <= 0x201f);
        if (!isMatch && !sameWhitespace && !samePunctuation) {
            return notFound;
        }
        matchByteIdx = matchNextByteIdx;
        matchIdx += matchAdv;
        if (!atPageEnd && endCh) {
            endByteIdx = endNextByteIdx;
            endIdx += endAdv;
        } else if (!nextPage()) {
            return notFound;
        }
        // treat "??" and "? ?" differently, since '?' could have been a word
        // character that's just missing an encoding (and '?' is the replacement
        // character); cf. https://code.google.com/archive/p/sumatrapdf/issues/1574
        int prevMatchByteIdx = matchByteIdx;
        int prevMatchCh = Utf8CodepointPrev(findText, prevMatchByteIdx);
        int curMatchCh = Utf8CodepointAtByte(findText, matchByteIdx);
        if (matchIdx < findTextLen && ((!isnoncjkwordchar(prevMatchCh) && (prevMatchCh != '?' || curMatchCh != '?')) ||
                                       (lookingAtWs && IsWsCodepoint(prevMatchCh)))) {
            SkipWhitespace(findText, findTextLen, matchIdx, matchByteIdx);
            SkipWhitespace(currentPageText, currentPageTextLen, endIdx, endByteIdx);
            while (endIdx >= currentPageTextLen && PageAllowed(currentPage + 1)) {
                if (!nextPage()) {
                    return notFound;
                }
                SkipWhitespace(currentPageText, currentPageTextLen, endIdx, endByteIdx);
            }
        }
    }
    if (matchWordEnd && endIdx > 0 && endIdx < currentPageTextLen && InsideWordAtByte(currentPageText, endByteIdx)) {
        return notFound;
    }

    return {currentPage, endIdx};
}

static int GetNextIndex(int textLen, int offset, bool forward) {
    int idx = offset + (forward ? 0 : -1);
    if (idx < 0 || idx >= textLen) {
        return -1;
    }
    return idx;
}

bool TextSearch::FindTextInPage(int pageNo, TextSearch::PageAndOffset* finalGlyph) {
    if (len(findText) == 0) {
        return false;
    }
    if (!pageNo) {
        pageNo = findPage;
    }
    findPage = pageNo;
    bool pattern = len(wildcardPattern) > 0;
    if (pattern && !MatchWildcards()) {
        return false;
    }

    for (;;) {
        if (WasCanceled(progressCb)) {
            return false;
        }
        int found = pattern || len(anchor) == 0 ? GetNextIndex(pageTextLen, findIndex, forward) : FindAnchor();
        if (found < 0) {
            return false;
        }
        findIndex = found + (forward ? 1 : 0);
        if (pattern && wildcardEnds[found] < 0) {
            continue;
        }
        PageAndOffset fg = pattern ? PageAndOffset{pageNo, wildcardEnds[found]} : MatchEnd(found);
        if (fg.page <= 0) {
            continue;
        }

        StartAt(pageNo, found);
        SelectUpTo(fg.page, fg.offset);
        findIndex = forward ? fg.offset : found;

        // Retry matches entirely outside the page's mediabox.
        if (len(result) == 0) {
            continue;
        }
        if (finalGlyph) {
            *finalGlyph = fg;
        }
        return true;
    }
}

// a chaptered doc may have laid out only the first chapter when this
// TextSearch was constructed; lay out the rest so a whole-document find
// covers every page, and grow pagesToSkip to match
void TextSearch::EnsureFullyLaidOut() {
    EnsureFullLayout(engine);
    int newPages = engine->PageCount();
    if (newPages == nPages) {
        return;
    }
    nPages = newPages;
    VecResize(pagesToSkip, nPages);
}

void TextSearch::StartSlice(int ms) {
    sliceMs = ms;
    sliceStart = GetTickCount64();
}

bool TextSearch::SliceUsedUp() const {
    return sliceMs > 0 && GetTickCount64() - sliceStart >= (u64)sliceMs;
}

// continues a search that paused (see sliceMs) where it stopped
Vec<TextSel>* TextSearch::Resume() {
    ReportIf(!paused);
    if (FindStartingAtPage(resumePage)) {
        return &result;
    }
    return nullptr;
}

bool TextSearch::FindStartingAtPage(int pageNo) {
    paused = false;
    if (len(findText) == 0) {
        return false;
    }

    EnsureFullyLaidOut();

    int lo = RestrictFirst();
    int hi = RestrictLast();
    if (pageNo < lo) {
        pageNo = forward ? lo : 0;
    } else if (pageNo > hi) {
        pageNo = forward ? nPages + 1 : hi;
    }

    int next = forward ? 1 : -1;
    while ((lo <= pageNo) && (pageNo <= hi) && !WasCanceled(progressCb)) {
        if (SliceUsedUp()) {
            paused = true;
            resumePage = pageNo;
            return false;
        }
        UpdateProgress(progressCb, pageNo, nPages);

        if (!PageAllowed(pageNo) || pagesToSkip[pageNo - 1]) {
            pageNo += next;
            continue;
        }

        PageSearchResult found = SearchPage(pageNo);
        if (found == PageSearchResult::Canceled) {
            break;
        }
        if (found != PageSearchResult::Found) {
            if (found == PageSearchResult::NotFound) {
                pagesToSkip[pageNo - 1] = true;
            }
            pageNo += next;
            continue;
        }
        return true;
    }

    // allow for the first/last page of the (restricted) range to be included next
    findPage = forward ? hi + 1 : lo - 1;

    return false;
}

Vec<TextSel>* TextSearch::FindFirst(int page, Str text) {
    SetText(text);

    if (FindStartingAtPage(page)) {
        return &result;
    }
    return nullptr;
}

TextSearch::PageSearchResult TextSearch::SearchPage(int pageNo) {
    Reset();
    if (!LoadPageText(pageNo)) {
        return PageSearchResult::Canceled;
    }
    findIndex = pageTextLen;
    if (len(pageText) == 0) {
        return PageSearchResult::Empty;
    }
    if (forward) {
        findIndex = 0;
    }
    PageAndOffset r;
    if (!FindTextInPage(pageNo, &r)) {
        return PageSearchResult::NotFound;
    }
    if (forward) {
        if (findPage != r.page) {
            findPage = r.page;
            if (!LoadPageText(findPage)) {
                return PageSearchResult::Canceled;
            }
        }
        findIndex = r.offset;
    }
    return PageSearchResult::Found;
}

Vec<TextSel>* TextSearch::FindFirstOnPage(int pageNo, Str text) {
    SetText(text);
    if (len(findText) == 0 || pageNo < 1 || pageNo > nPages) {
        return nullptr;
    }
    return SearchPage(pageNo) == PageSearchResult::Found ? &result : nullptr;
}

Vec<TextSel>* TextSearch::FindNext() {
    ReportIf(len(findText) == 0);
    if (len(findText) == 0) {
        return nullptr;
    }

    if (WasCanceled(progressCb)) {
        return nullptr;
    }
    UpdateProgress(progressCb, findPage, nPages);

    PageAndOffset finalGlyph;
    if (FindTextInPage(findPage, &finalGlyph)) {
        if (forward) {
            findPage = finalGlyph.page;
            findIndex = finalGlyph.offset;
            if (!LoadPageText(findPage)) {
                return nullptr;
            }
        }
        return &result;
    }

    auto next = forward ? 1 : -1;
    if (FindStartingAtPage(findPage + next)) {
        return &result;
    }
    return nullptr;
}
