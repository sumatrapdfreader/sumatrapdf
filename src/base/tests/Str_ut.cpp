/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include <locale.h>

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

static_assert(len(Str{}) == 0);
static_assert(StrL("ab").len == 2);
static_assert(StrL("xyz").s[0] == 'x');
static constinit Str kStrLConstInit = StrL("hello");

template <typename T>
concept CanNegate = requires(T v) {
    !v;
};

static_assert(!CanNegate<Str>);
static_assert(!CanNegate<WStr>);

static void StrReplaceTest() {
    struct {
        Str string, find, replace, result;
    } data[] = {
        {StrL("golagon"), StrL("gon"), StrL("rabato"), StrL("golarabato")},
        {StrL("a"), StrL("a"), StrL("bor"), StrL("bor")},
        {StrL("abora"), StrL("a"), StrL(""), StrL("bor")},
        {StrL("aaaaaa"), StrL("a"), StrL("b"), StrL("bbbbbb")},
        {StrL("aba"), StrL("a"), StrL("ccc"), StrL("cccbccc")},
        {StrL("Aba"), StrL("a"), StrL("c"), StrL("Abc")},
        {StrL("abc"), StrL("abc"), StrL(""), StrL("")},
        {Str(), StrL("a"), StrL("b"), Str()},
        {StrL("a"), StrL(""), StrL("b"), Str()},
        {StrL("a"), StrL("b"), Str(), Str()},
    };
    for (size_t i = 0; i < dimof(data); i++) {
        TempStr result = str::ReplaceTemp(data[i].string, data[i].find, data[i].replace);
        utassert(str::Eq(result, data[i].result));
    }
}

static void CountWordsOne(Str s, int words, int chars) {
    WordCount wc;
    CountWords(s, wc);
    utassert(wc.words == words);
    utassert(wc.chars == chars);
}

static void CountWordsTest() {
    CountWordsOne({}, 0, 0);
    CountWordsOne(StrL("  \n\t "), 0, 0);
    CountWordsOne(StrL("Hello, world!"), 2, 12);
    CountWordsOne(StrL("don't e.g. - 42"), 3, 12);
    // "a — b": an em dash alone isn't a word
    CountWordsOne(StrL("a \xe2\x80\x94 b"), 2, 3);
    CountWordsOne(StrL("line one\nline\ttwo"), 4, 14);
    // "zażółć gęślą" (NBSP between): Polish letters, non-breaking space
    CountWordsOne(StrL("za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87\xc2\xa0g\xc4\x99\xc5\x9bl\xc4\x85"), 2, 11);
    // "日本語abc": 3 ideographs + 1 Latin word
    CountWordsOne(StrL("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"
                       "abc"),
                  4, 6);
}

// a table as cmd/gen-code.ts emits it: name\0 then the number as zigzag LEB128
// (10 -> 0x14, -3 -> 0x05, 0x1234 -> 0xe8 0x48), ending with \0
static void StrSeqNumTest() {
    SeqStrNum seq =
        "foo\0\x14"
        "bar\0\x05"
        "baz\0\xe8\x48"
        "\0";

    utassert(str::Eq(SeqStrNumStrByNumber(seq, 10), StrL("foo")));
    utassert(str::Eq(SeqStrNumStrByNumber(seq, 0x1234), StrL("baz")));
    utassert(len(SeqStrNumStrByNumber(seq, 99)) == 0);

    i64 found = 0;
    utassert(SeqStrNumIndexIS(seq, StrL("BAR"), &found) == 1 && found == -3);
    utassert(SeqStrNumIndexIS(seq, StrL("missing"), &found) == -1);

    int off = 0;
    int idx = 0;
    utassert(SeqStrNumAdvance(seq, off, &idx));
    utassert(idx == 1);
    i64 num = 0;
    Str s = SeqStrNumAt(seq, off, &num);
    utassert(str::Eq(s, StrL("bar")) && num == -3);
    utassert(SeqStrNumAdvance(seq, off, &idx));
    s = SeqStrNumAt(seq, off, &num);
    utassert(str::Eq(s, StrL("baz")) && num == 0x1234);
}

static void StrSeqTest() {
    static const char seqData[] = "foo\0a\0bar\0";
    Str s(seqData, (int)(sizeof(seqData) - 1));

    Str item = SeqStrFirst(s.s);
    utassert(str::Eq(item, StrL("foo")));
    item = SeqStrNext(item);
    utassert(str::Eq(item, StrL("a")));
    item = SeqStrNext(item);
    utassert(str::Eq(item, StrL("bar")));
    item = SeqStrNext(item);
    utassert(len(item) == 0);
    utassert(len(SeqStrFirst(nullptr)) == 0);
    utassert(len(SeqStrNext({})) == 0);

    utassert(0 == SeqStrIndex(s.s, StrL("foo")));
    utassert(1 == SeqStrIndex(s.s, StrL("a")));
    utassert(2 == SeqStrIndex(s.s, StrL("bar")));

    utassert(str::Eq(StrL("foo"), SeqStrByIndex(s.s, 0)));
    utassert(str::Eq(StrL("a"), SeqStrByIndex(s.s, 1)));
    utassert(str::Eq(StrL("bar"), SeqStrByIndex(s.s, 2)));

    utassert(0 == SeqStrIndex(s.s, StrL("foo")));
    utassert(1 == SeqStrIndex(s.s, StrL("a")));
    utassert(2 == SeqStrIndex(s.s, StrL("bar")));
    utassert(-1 == SeqStrIndex(s.s, StrL("fo")));
    utassert(-1 == SeqStrIndex(s.s, StrL("")));
    utassert(-1 == SeqStrIndex(s.s, StrL("ab")));
    utassert(-1 == SeqStrIndex(s.s, StrL("baro")));
    utassert(-1 == SeqStrIndex(s.s, StrL("ba")));
    utassert(0 == SeqStrIndexIS(s.s, StrL(" F O O ")));
    utassert(2 == SeqStrIndexIS(s.s, StrL("B A R")));
    utassert(-1 == SeqStrIndexIS(s.s, StrL("fo")));
    utassert(-1 == SeqStrIndexIS(nullptr, StrL("foo")));
}

static void StrIsDigitTest() {
    Str nonDigits = StrL("/:.bz{}");
    Str digits = StrL("0123456789");
    for (int i = 0; i < len(nonDigits); i++) {
        utassert(!str::IsDigit(nonDigits.s[i]));
    }
    for (int i = 0; i < len(digits); i++) {
        utassert(str::IsDigit(digits.s[i]));
    }

    WStr nonDigitsW = L"/:.bz{}";
    WStr digitsW = L"0123456789";
    for (int i = 0; i < len(nonDigitsW); i++) {
        utassert(!wstr::IsDigit(nonDigitsW.s[i]));
    }
    for (int i = 0; i < len(digitsW); i++) {
        utassert(wstr::IsDigit(digitsW.s[i]));
    }
}

static void StrUrlExtractTest() {
    utassert(len(url::GetFileNameTemp(StrL(""))) == 0);
    utassert(len(url::GetFileNameTemp(StrL("#hash_only"))) == 0);
    utassert(len(url::GetFileNameTemp(StrL("?query=only"))) == 0);
    TempStr fileName = url::GetFileNameTemp(StrL("http://example.net/filename.ext"));
    utassert(str::Eq(fileName, StrL("filename.ext")));
    fileName = url::GetFileNameTemp(StrL("http://example.net/filename.ext#with_hash"));
    utassert(str::Eq(fileName, StrL("filename.ext")));
    fileName = url::GetFileNameTemp(StrL("http://example.net/path/to/filename.ext?more=data"));
    utassert(str::Eq(fileName, StrL("filename.ext")));
    fileName = url::GetFileNameTemp(StrL("http://example.net/pa%74h/na%2f%6d%65%2ee%78t"));
    utassert(str::Eq(fileName, StrL("na/me.ext")));
    fileName = url::GetFileNameTemp(StrL("http://example.net/%E2%82%AC"));
    utassert(str::Eq(fileName, StrL("\xE2\x82\xaC")));
    TempStr wiki =
        url::DecodeTemp(StrL("https://ru.wikipedia.org/wiki/"
                             "%D0%AD%D0%BD%D0%B5%D1%80%D0%B3%D0%B8%D1%8F_%E2%80%94_%D0%91%D1%83%D1%80%D0%B0%D0%BD"));
    utassert(str::Eq(wiki, StrL("https://ru.wikipedia.org/wiki/"
                                "\xD0\xAD\xD0\xBD\xD0\xB5\xD1\x80\xD0\xB3\xD0\xB8\xD1\x8F_\xE2\x80\x94_"
                                "\xD0\x91\xD1\x83\xD1\x80\xD0\xB0\xD0\xBD")));
    utassert(len(url::DecodeTemp({})) == 0);
    utassert(str::Eq(url::DecodeTemp(StrL("nothing to decode")), StrL("nothing to decode")));
    // a stray or truncated escape is left alone
    utassert(str::Eq(url::DecodeTemp(StrL("100%")), StrL("100%")));
    utassert(str::Eq(url::DecodeTemp(StrL("%zz%41")), StrL("%zzA")));

    // decoding shrinks the string, so the result's len must match its bytes, or
    // the bytes past the NUL travel with it into anything that copies by len
    // (issue #5926). str::Eq stops at the NUL and can't see that, so compare
    // the lengths directly.
    TempStr decoded = url::DecodeTemp(StrL("umlaut_test_%C3%A4.html"));
    utassert(len(decoded) == LenL("umlaut_test_\xC3\xA4.html"));
    TempStr joined = str::JoinTemp(StrL("dir\\"), decoded);
    utassert(str::Eq(joined, StrL("dir\\umlaut_test_\xC3\xA4.html")));
    utassert(len(joined) == LenL("dir\\umlaut_test_\xC3\xA4.html"));
    utassert(len(url::GetFullPathTemp(StrL("na%2Fme.ext?q=1"))) == LenL("na/me.ext"));
    utassert(len(url::GetFileNameTemp(StrL("http://example.net/na%2Fme.ext"))) == LenL("na/me.ext"));

    // query-value encoding: reserved URL chars must not stay as syntax
    // (discussion #6029: UrlEscapeW left '?' alone so "me?" became a new query)
    utassert(str::Eq(url::EncodeTemp(StrL("")), StrL("")));
    utassert(len(url::EncodeTemp({})) == 0);
    utassert(str::Eq(url::EncodeTemp(StrL("play with me? he asked")), StrL("play%20with%20me%3F%20he%20asked")));
    utassert(str::Eq(url::EncodeTemp(StrL("play with me?\" he asked")), StrL("play%20with%20me%3F%22%20he%20asked")));
    utassert(str::Eq(url::EncodeTemp(StrL("a&b=c#d/e~f_g-h.i")), StrL("a%26b%3Dc%23d%2Fe~f_g-h.i")));
    // euro sign: 3 UTF-8 bytes → 9 encoded chars
    utassert(str::Eq(url::EncodeTemp(StrL("\xE2\x82\xAC")), StrL("%E2%82%AC")));
    utassert(str::Eq(url::DecodeTemp(url::EncodeTemp(StrL("caf\xC3\xA9?x=\"y\""))), StrL("caf\xC3\xA9?x=\"y\"")));
    // path encoding keeps '/' so a relative url with a space in a segment is valid
    utassert(str::Eq(url::EncodePathTemp(StrL("")), StrL("")));
    utassert(len(url::EncodePathTemp({})) == 0);
    utassert(str::Eq(url::EncodePathTemp(StrL("Test Test.html")), StrL("Test%20Test.html")));
    utassert(str::Eq(url::EncodePathTemp(StrL("dir/Test Test.html")), StrL("dir/Test%20Test.html")));
    utassert(str::Eq(url::EncodePathTemp(StrL("a/b c/d")), StrL("a/b%20c/d")));
    utassert(str::Eq(url::EncodePathTemp(StrL("C#1.md")), StrL("C%231.md")));
    utassert(str::Eq(url::DecodeTemp(url::EncodePathTemp(StrL("dir/Test Test.html"))), StrL("dir/Test Test.html")));
    utassert(str::Eq(url::DecodeTemp(url::EncodePathTemp(StrL("a/C#1 & 100%.md"))), StrL("a/C#1 & 100%.md")));
    // every url-special character legal in a Windows file name round-trips and
    // none is left literal: '/' is the only byte the path encoder passes through
    Str specials = StrL("dir/ !#$%&'()+,;=@[]^`{}~ caf\xC3\xA9.md");
    TempStr encSpecials = url::EncodePathTemp(specials);
    utassert(str::Eq(url::DecodeTemp(encSpecials), specials));
    Str mustEncode = StrL(" !#$&'()+,;=@[]^`{}");
    for (int i = 0; i < len(mustEncode); i++) {
        utassert(str::IndexOfChar(encSpecials, mustEncode.s[i]) < 0);
    }
    // the separator after "dir" is the only '/' left
    utassert(str::IndexOfChar(encSpecials, '/') == 3);
    utassert(str::IndexOfChar(Str(encSpecials.s + 4, encSpecials.len - 4), '/') < 0);

    bool truncated = true;
    TempStr fit = url::EncodeMayTruncateTemp(StrL("abc"), 100, &truncated);
    utassert(!truncated && str::Eq(fit, StrL("abc")));
    truncated = false;
    TempStr cut = url::EncodeMayTruncateTemp(StrL("ab?cd"), 5, &truncated);
    // 'a' 'b' then '?' is %3F (3 chars) → "ab" is 2, "ab%3F" is 5, so "ab?" fits
    utassert(truncated && str::Eq(cut, StrL("ab%3F")));
    truncated = false;
    cut = url::EncodeMayTruncateTemp(StrL("ab?cd"), 4, &truncated);
    utassert(truncated && str::Eq(cut, StrL("ab")));
    // don't split a multi-byte character: euro is 9 encoded chars
    truncated = false;
    cut = url::EncodeMayTruncateTemp(StrL("x\xE2\x82\xACy"), 4, &truncated);
    utassert(truncated && str::Eq(cut, StrL("x")));
}

// Run fn once with no external buf, once with a stack buf of random size 1..128.
// was str::Builder::UsesExternalBuf(); only these tests care whether the
// storage is still the lent buffer rather than a heap block of the Builder's own
static bool UsesExternalBuf(const str::Builder& b) {
    return !b.els || b.cap < 0;
}

static void StrBuilderRunTwice(void (*fn)(str::Builder&)) {
    {
        str::Builder b;
        fn(b);
    }
    {
        char stack[128];
        int n = 1 + (rand() % 128); // 1..128
        str::Builder b;
        b.UseExternalBuffer(Str(stack, n));
        fn(b);
    }
}

static void StrBuilderContainsAppend(str::Builder& str) {
    utassert(len(str) == 0);
    str.Append(StrL("blah"));
    utassert(str.begin() != nullptr);
    utassert(str::Contains(str, StrL("blah")));
    utassert(str::Contains(str, StrL("ah")));
    utassert(str::Contains(str, StrL("h")));
    utassert(!str::Contains(str, StrL("lahd")));
    utassert(!str::Contains(str, StrL("blahd")));
    utassert(!str::Contains(str, StrL("blas")));
    utassert(str::Eq(ToStr(str), StrL("blah")));
    str.Append(StrL("lost"));
    utassert(str::Eq(ToStr(str), StrL("blahlost")));
    utassert(str::Contains(str, StrL("blahlost")));
    utassert(str::Contains(str, StrL("ahlo")));
}

static void StrBuilderGrowPastExternal(str::Builder& str) {
    str.Append(StrL("blah"));
    utassert(str::Eq(ToStr(str), StrL("blah")));
    str.Append(StrL("lost"));
    utassert(str::Eq(ToStr(str), StrL("blahlost")));
    str.Reset();
    // 200 chars always exceeds external scratch of at most 128
    for (int i = 0; i < 200; i++) {
        str.AppendChar((char)i);
    }
    utassert(!UsesExternalBuf(str));
    for (int i = 0; i < 200; i++) {
        utassert(str[i] == (char)i);
    }
}

static void StrBuilderRemoveAtStaysOnHeap(str::Builder& str) {
    // Grow past any external buf (max 128) so storage is on the heap.
    for (int i = 0; i < 200; i++) {
        str.AppendChar((char)('a' + (i % 26)));
    }
    uintptr_t heap = (uintptr_t)str.begin();
    utassert(!UsesExternalBuf(str));
    // RemoveAt shrinks len; further appends must not switch back to external
    // (that would lose data and leak the heap allocation).
    str.RemoveAt(0, 190);
    utassert(len(str) == 10);
    utassert((uintptr_t)str.begin() == heap);
    str.Append(StrL("xyz"));
    utassert((uintptr_t)str.begin() == heap);
    // last 10 of 200 chars (i=190..199): i%26 => 8..17 => "ijklmnopqr"
    utassert(str::Eq(ToStr(str), StrL("ijklmnopqrxyz")));
}

static void StrBuilderManyAppends(str::Builder& str) {
    for (int i = 0; i < 50; i++) {
        str.Append(StrL("01234567890123456789"));
    }
    utassert(len(str) == 1000);
    utassert(str::StartsWith(ToStr(str), StrL("01234567890123456789")));
    utassert(str::EndsWith(ToStr(str), StrL("01234567890123456789")));
}

static void StrBuilderTakeStr(str::Builder& str) {
    str.Append(StrL("hello"));
    char* before = str.begin();
    bool wasExternal = UsesExternalBuf(str);
    Str taken = str.TakeStr();
    utassert(str::Eq(taken, StrL("hello")));
    if (wasExternal) {
        // data was in the external buffer; TakeStr must copy
        utassert(taken.s != before);
    }
    str::Free(taken);
    utassert(len(str) == 0);
}

// BuilderReserve() allocates up front, so content that stays under it never
// reallocates
static void StrBuilderReserve() {
    str::Builder str;
    str.Reserve(1024);
    uintptr_t heap = (uintptr_t)str.begin();
    utassert(heap != 0);
    for (int i = 0; i < 50; i++) {
        str.Append(StrL("01234567890123456789"));
    }
    // 50*20 = 1000 chars < 1024, so no further realloc
    utassert((uintptr_t)str.begin() == heap);

    // reserving less than an external buf already holds keeps the buf
    char stack[64];
    str::Builder str2;
    str2.UseExternalBuffer(Str(stack, sizeofi(stack)));
    str2.Reserve(16);
    utassert(UsesExternalBuf(str2));
    utassert((uintptr_t)str2.begin() == (uintptr_t)stack);
}

static void StrBuilderArena() {
    Arena* a = ArenaNew();
    str::Builder b(a);
    b.Reserve(64);
    b.Append(StrL("hello"));
    b.Append(StrL(" "));
    b.Append(StrL("arena"));
    utassert(str::Eq(ToStr(b), StrL("hello arena")));
    ArenaDelete(a);
}

void strStrTest() {
    StrBuilderRunTwice(StrBuilderContainsAppend);
    StrBuilderRunTwice(StrBuilderGrowPastExternal);
    StrBuilderRunTwice(StrBuilderRemoveAtStaysOnHeap);
    StrBuilderRunTwice(StrBuilderManyAppends);
    StrBuilderRunTwice(StrBuilderTakeStr);
    StrBuilderReserve();
    StrBuilderArena();
}

// --- wstr::Builder: AppendChar/Append/RemoveLast/LastChar/TakeStr and
// the lent buffer are left, so that is all there is to cover ---

static void wstrBuilderTest() {
    // grows out of the lent buffer and keeps the content
    WCHAR stack[8];
    wstr::Builder b;
    b.UseExternalBuffer(WStr(stack, dimofi(stack)));
    utassert(b.els == stack);
    for (int i = 0; i < 100; i++) {
        b.AppendChar((WCHAR)(L'a' + (i % 26)));
    }
    utassert(len(b) == 100);
    utassert(b.els != stack); // moved to the heap
    utassert(b.LastChar() == (WCHAR)(L'a' + (99 % 26)));

    utassert(b.RemoveLast() == (WCHAR)(L'a' + (99 % 26)));
    utassert(len(b) == 99);
    utassert(b.LastChar() == (WCHAR)(L'a' + (98 % 26)));

    b.Append(L"xyz");
    utassert(len(b) == 102);
    utassert(wstr::EndsWith(ToWStr(b), L"xyz"));

    // TakeStr hands the heap block over and leaves the Builder empty
    WStr taken = b.TakeStr();
    utassert(len(taken) == 102);
    utassert(wstr::EndsWith(taken, L"xyz"));
    wstr::Free(taken);
    utassert(len(b) == 0);

    // content that still fits the lent buffer stays in it, and TakeStr copies
    wstr::Builder b2;
    b2.UseExternalBuffer(WStr(stack, dimofi(stack)));
    b2.Append(L"abc");
    utassert(b2.els == stack);
    WStr taken2 = b2.TakeStr();
    utassert(wstr::Eq(taken2, L"abc"));
    utassert(taken2.s != stack);
    wstr::Free(taken2);
}

// case-insensitive Find/Contains must work for non-Latin scripts, not just
// ASCII (issue #5717: TOC "*" palette search was case-sensitive for Cyrillic)
static void StrFindITest() {
    // ASCII still works (fast path, regression guard)
    Str hello = StrL("Hello World");
    utassert(str::ContainsI(hello, StrL("hello")));
    utassert(str::ContainsI(hello, StrL("WORLD")));
    utassert(!str::ContainsI(hello, StrL("xyz")));
    utassert(str::IndexOfI(hello, StrL("WORLD")) == 6);

    // Cyrillic: "Привет" (capitalized) vs "привет" (lowercase needle)
    Str privetCap = StrL("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");
    Str privetLow = StrL("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");
    utassert(str::Contains(privetCap, privetCap));
    utassert(!str::Contains(privetCap, privetLow)); // case-sensitive: no match
    utassert(str::ContainsI(privetCap, privetLow)); // case-insensitive: matches
    utassert(str::ContainsI(privetLow, privetCap)); // and the reverse
    utassert(str::IndexOfI(privetCap, privetLow) == 0);

    // mixed ASCII + Cyrillic: the returned offset must be the correct byte
    // offset into the original UTF-8 string ("abc " is 4 bytes)
    Str mixed = StrL("abc \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");
    utassert(str::IndexOfI(mixed, privetLow) == 4);
    utassert(str::IndexOfI(mixed, StrL("xyz")) < 0);

    // Greek: "ΛΟΓΟΣ" vs "λογος"
    Str logosCap = StrL("\xCE\x9B\xCE\x9F\xCE\x93\xCE\x9F\xCE\xA3");
    Str logosLow = StrL("\xCE\xBB\xCE\xBF\xCE\xB3\xCE\xBF\xCF\x83");
    utassert(str::ContainsI(logosCap, logosLow));
}

static void StrCutTest() {
    Str s = StrL("key=value");

    // Cut: split around first occurrence
    Str before, after;
    utassert(str::Cut(s, StrL("="), &before, &after));
    utassert(str::Eq(before, StrL("key")) && str::Eq(after, StrL("value")));

    // only one side requested
    after = {};
    utassert(str::Cut(s, StrL("="), nullptr, &after) && str::Eq(after, StrL("value")));
    before = {};
    utassert(str::Cut(s, StrL("="), &before, nullptr) && str::Eq(before, StrL("key")));

    // separator not found: returns false, before = whole string, after = {}
    before = {};
    after = StrL("sentinel");
    utassert(!str::Cut(s, StrL("#"), &before, &after));
    utassert(str::Eq(before, s) && len(after) == 0);

    // separator at the very end -> after is empty but Cut returns true
    utassert(str::Cut(s, StrL("value"), &before, &after));
    utassert(str::Eq(before, StrL("key=")) && len(after) == 0);

    // multi-char separator, only first occurrence splits
    utassert(str::Cut(StrL("a::b::c"), StrL("::"), &before, &after));
    utassert(str::Eq(before, StrL("a")) && str::Eq(after, StrL("b::c")));
}

// must not depend on sizeof(WCHAR), which is 4 on Linux and macOS
static void Utf16ToUtf8Test() {
    // "Aé€😀" plus an unpaired high surrogate
    Str le = Str("A\0\xE9\0\xAC\x20\x3D\xD8\x00\xDE\x00\xD8", 12);
    Str be = Str("\0A\0\xE9\x20\xAC\xD8\x3D\xDE\x00\xD8\x00", 12);
    Str want = StrL("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xEF\xBF\xBD");
    utassert(str::Eq(strconv::Utf16ToUtf8Temp(le, strconv::ByteOrder::LittleEndian), want));
    utassert(str::Eq(strconv::Utf16ToUtf8Temp(be, strconv::ByteOrder::BigEndian), want));
    utassert(len(strconv::Utf16ToUtf8Temp(Str("A", 1), strconv::ByteOrder::LittleEndian)) == 0);
}

// a view into a larger string: nothing to normalize must not write s.s[len]
static void StrNormalizeNewlinesViewTest() {
    char buf[] = "abcXYZ";
    Str view(buf, 3);
    str::NormalizeNewlinesToLFInPlace(view);
    utassert(len(view) == 3);
    utassert(buf[3] == 'X');

    char buf2[] = "a\r\nbXYZ";
    Str view2(buf2, 4);
    str::NormalizeNewlinesToLFInPlace(view2);
    utassert(str::Eq(view2, StrL("a\nb")));
    utassert(buf2[4] == 'X');
}

static void StrNormalizeNewlinesToLFInPlaceTest() {
    // CRLF and lone CR become LF, empty lines survive
    char buf[64];
    auto norm = [&buf](const char* in) -> Str {
        Str s = Str(buf, str::BufSet(Str(buf, sizeofi(buf)), Str(in)));
        str::NormalizeNewlinesToLFInPlace(s);
        return s;
    };
    utassert(str::Eq(norm("a\r\nb"), StrL("a\nb")));
    utassert(str::Eq(norm("a\rb"), StrL("a\nb")));
    utassert(str::Eq(norm("a\nb"), StrL("a\nb")));
    utassert(str::Eq(norm("a\r\n\r\nb"), StrL("a\n\nb")));
    utassert(str::Eq(norm("a\r\n"), StrL("a\n")));
    utassert(len(norm("")) == 0);

    // len is updated and the result stays nul-terminated
    Str s = Str(buf, str::BufSet(Str(buf, sizeofi(buf)), StrL("x\r\ny\r\n")));
    utassert(str::NormalizeNewlinesToLFInPlace(s) == 4 && s.len == 4 && s.s[4] == 0);
}

static void StrLFToCRLFTempTest() {
    // bare LF becomes CRLF, an existing CRLF is left alone
    utassert(str::Eq(str::LFToCRLFTemp(StrL("a\nb")), StrL("a\r\nb")));
    utassert(str::Eq(str::LFToCRLFTemp(StrL("a\r\nb")), StrL("a\r\nb")));
    utassert(str::Eq(str::LFToCRLFTemp(StrL("\na\n")), StrL("\r\na\r\n")));
    utassert(str::Eq(str::LFToCRLFTemp(StrL("a\n\nb")), StrL("a\r\n\r\nb")));

    // nothing to do: returns s as-is, no allocation
    Str s = StrL("abc");
    TempStr res = str::LFToCRLFTemp(s);
    utassert(res.s == s.s && res.len == s.len);
    utassert(len(str::LFToCRLFTemp(Str{})) == 0);
}

static void StrTrimWsTest() {
    // TrimWs / TrimNonWs eat from the front and report how much they ate
    Str s = StrL("  \t ab c");
    utassert(str::TrimWs(s) == 4 && str::Eq(s, StrL("ab c")));
    utassert(str::TrimWs(s) == 0 && str::Eq(s, StrL("ab c")));
    utassert(str::TrimNonWs(s) == 2 && str::Eq(s, StrL(" c")));

    s = StrL("   ");
    utassert(str::TrimWs(s) == 3 && len(s) == 0);
    s = StrL("");
    utassert(str::TrimWs(s) == 0 && str::TrimNonWs(s) == 0);

    // NextWord walks the whitespace-separated words
    Str rest = StrL("  one\ttwo\r\nthree  ");
    utassert(str::Eq(str::NextWord(rest), StrL("one")));
    utassert(str::Eq(str::NextWord(rest), StrL("two")));
    utassert(str::Eq(str::NextWord(rest), StrL("three")));
    utassert(len(str::NextWord(rest)) == 0);

    rest = StrL(" \t ");
    utassert(len(str::NextWord(rest)) == 0);

    // TrimWsBoth narrows the view without touching its data
    Str orig = StrL(" \t a b \n");
    Str trimmed = orig;
    utassert(str::TrimWsBoth(trimmed) == 5 && str::Eq(trimmed, StrL("a b")));
    trimmed = orig;
    utassert(str::TrimWs(trimmed) == 3 && str::Eq(trimmed, StrL("a b \n")));

    trimmed = StrL("  ");
    utassert(str::TrimWsBoth(trimmed) == 2 && len(trimmed) == 0);
    trimmed = {};
    utassert(str::TrimWsBoth(trimmed) == 0 && str::IsNull(trimmed));

    trimmed = StrL("---name");
    utassert(str::TrimChar(trimmed, '-') == 3 && str::Eq(trimmed, StrL("name")));

    Str writable = str::Dup(StrL("name \r\n"));
    utassert(str::TrimSuffixWhitespace(writable) == 3 && str::Eq(writable, StrL("name")));
    str::Free(writable);
}

static void StrNextLineTest() {
    Str line, rest;

    // LF, CR and CRLF are all single line terminators
    rest = StrL("a\nb\rc\r\nd");
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("a")));
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("b")));
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("c")));
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("d")));
    utassert(!str::NextLine(rest, line, rest));

    // empty input -> no line
    rest = Str{};
    utassert(!str::NextLine(rest, line, rest));

    // a trailing terminator does not yield an extra empty line
    rest = StrL("a\n");
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("a")));
    utassert(!str::NextLine(rest, line, rest));

    // empty lines are returned as empty (not skipped)
    rest = StrL("\n\nx");
    utassert(str::NextLine(rest, line, rest) && len(line) == 0);
    utassert(str::NextLine(rest, line, rest) && len(line) == 0);
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("x")));
    utassert(!str::NextLine(rest, line, rest));

    // final line without a terminator
    rest = StrL("only");
    utassert(str::NextLine(rest, line, rest) && str::Eq(line, StrL("only")));
    utassert(len(rest) == 0);
    utassert(!str::NextLine(rest, line, rest));
}

static void StrStartsWithTest() {
    char emptyBuf1[] = "";
    char emptyBuf2[] = "";
    Str empty1(emptyBuf1, 0);
    Str empty2(emptyBuf2, 0);
    utassert(str::StartsWith(StrL("abc"), empty1));
    utassert(str::StartsWith(empty1, empty2));
    utassert(str::StartsWithI(StrL("abc"), empty1));
    utassert(str::StartsWithI(empty1, empty2));

    WCHAR emptyWBuf1[] = L"";
    WCHAR emptyWBuf2[] = L"";
    WStr emptyW1(emptyWBuf1, 0);
    WStr emptyW2(emptyWBuf2, 0);
    utassert(wstr::StartsWith(WStrL(L"abc"), emptyW1));
    utassert(wstr::StartsWith(emptyW1, emptyW2));
    utassert(wstr::StartsWithI(WStrL(L"abc"), emptyW1));
    utassert(wstr::StartsWithI(emptyW1, emptyW2));

    utassert(str::StartsWithAny(StrL("+foo"), "+-"));
    utassert(str::StartsWithAny(StrL("-foo"), "+-"));
    utassert(!str::StartsWithAny(StrL("foo"), "+-"));
    utassert(!str::StartsWithAny(StrL(""), "+-"));
    utassert(!str::StartsWithAny(empty1, "+-"));
    utassert(!str::StartsWithAny(StrL("+foo"), ""));
    utassert(!str::StartsWithAny(StrL("+foo"), nullptr));

    Str tp = StrL("Global PageDown");
    utassert(str::TrimPrefixI(tp, StrL("global")) == 6);
    utassert(str::Eq(tp, StrL(" PageDown")));
    utassert(str::TrimPrefixI(tp, StrL("global")) == 0);

    Str emptyPrefix = StrL("abc");
    utassert(str::TrimPrefix(emptyPrefix, {}) == 0 && str::Eq(emptyPrefix, StrL("abc")));
    utassert(str::TrimPrefixI(emptyPrefix, {}) == 0 && str::Eq(emptyPrefix, StrL("abc")));
    Str nullStr;
    utassert(str::TrimPrefix(nullStr, StrL("abc")) == 0);
    utassert(str::TrimPrefixI(nullStr, StrL("abc")) == 0);

    Str t1 = StrL("+-PageDown");
    utassert(str::TrimAny(t1, "+-") == 2);
    utassert(str::Eq(t1, StrL("PageDown")));
    utassert(str::TrimAny(t1, "+-") == 0);
    utassert(str::Eq(t1, StrL("PageDown")));

    Str t2 = StrL("PageDown");
    utassert(!str::TrimAny(t2, "+-"));
    utassert(str::Eq(t2, StrL("PageDown")));

    Str t3 = StrL("---");
    utassert(str::TrimAny(t3, "-") == 3);
    utassert(len(t3) == 0);

    Str t4 = StrL(" \t+ - PageDown");
    utassert(str::TrimAny(t4, " \t+-") == 6);
    utassert(str::Eq(t4, StrL("PageDown")));
}

// nothing to allocate is an empty Str, not an allocation of nothing - and a
// negative length asks for close to 2^64 bytes once it is widened, so it is
// the same answer rather than a terminator written at a negative offset
static void AllocStrTempTest() {
    Str none = AllocStrTemp(0);
    utassert(none.s == nullptr && none.len == 0);
    Str negative = AllocStrTemp(-1);
    utassert(negative.s == nullptr && negative.len == 0);
    Str huge = AllocStrTemp(-1000000);
    utassert(huge.s == nullptr && huge.len == 0);

    Str one = AllocStrTemp(1);
    utassert(one.s != nullptr && one.len == 1 && one.s[1] == 0);
}

static void TextDirectionTest() {
    // "Tools" in Arabic and in Hebrew
    Str ar = StrL("\xd8\xa3\xd8\xaf\xd9\x88\xd8\xa7\xd8\xaa");
    Str he = StrL("\xd7\x9b\xd7\x9c\xd7\x99\xd7\x9d");
    utassert(GuessTextDirection(ar) == TextDirection::Rtl);
    utassert(GuessTextDirection(he) == TextDirection::Rtl);
    utassert(GuessTextDirection(StrL("Ctrl + K")) == TextDirection::Ltr);
    utassert(GuessTextDirection(StrL("\xd0\x9f\xd0\xb0")) == TextDirection::Ltr);
    utassert(GuessTextDirection(StrL("12 (3) \xe2\x80\xa6")) == TextDirection::Neutral);
    utassert(GuessTextDirection(Str{}) == TextDirection::Neutral);
    // the first letter decides, wherever it is
    utassert(GuessTextDirection(str::JoinTemp(StrL("1. "), ar, StrL(" PDF"))) == TextDirection::Rtl);
    utassert(GuessTextDirection(str::JoinTemp(StrL("PDF "), ar)) == TextDirection::Ltr);
    utassert(HasRtlLetter(str::JoinTemp(StrL("PDF "), ar)));
    utassert(!HasRtlLetter(StrL("PDF 12")));
}

void StrTest() {
    AllocStrTempTest();
    TextDirectionTest();

    char buf[32];
    Str str = StrL("a string");
    utassert(str.len == 8);
    utassert(str::Eq(str, StrL("a string")) && str::Eq(str, str));
    utassert(!str::Eq(str, Str{}) && !str::Eq(str, StrL("A String")));
    utassert(str::EqI(str, StrL("A String")) && str::EqI(str, str));
    utassert(!str::EqI(str, Str{}) && str::EqI(Str{}, Str{}));
    utassert(str::EqI(Str("AbCx", 3), Str("abcY", 3)));
    utassert(!str::EqI(Str("AbCx", 3), Str("abcY", 4)));
    utassert(str::EqN(StrL("abcd"), StrL("abce"), 3) && !str::EqN(StrL("abcd"), StrL("Abcd"), 3));
    utassert(str::StartsWith(str, StrL("a s")) && str::StartsWithI(str, StrL("A Str")));
    utassert(!str::StartsWith(str, StrL("Astr")));
    Str withoutPrefix = str;
    utassert(str::TrimPrefix(withoutPrefix, StrL("a ")) == 2 && str::Eq(withoutPrefix, StrL("string")));
    utassert(str::TrimPrefix(withoutPrefix, StrL("a ")) == 0 && str::Eq(withoutPrefix, StrL("string")));
    utassert(str::EndsWith(str, StrL("ing")) && str::EndsWithI(str, StrL("ING")));
    utassert(!str::EndsWith(str, StrL("ung")));
    utassert(str::ContainsChar(str, 's') && !str::ContainsChar(str, 'S'));
    utassert(str::IndexOfChar(str, 's') == 2);
    utassert(str::IndexOfChar(str, 'g') == 7);
    utassert(!str::ContainsChar(str, 'x'));
    utassert(!str::ContainsChar(Str{}, 'a'));
    utassert(str::ContainsCharAny(str, StrL("xyz g")));  // matches the space and 'g'
    utassert(str::ContainsCharAny(str, StrL("s")));      // single candidate
    utassert(!str::ContainsCharAny(str, StrL("XYZ")));   // none present (case-sensitive)
    utassert(!str::ContainsCharAny(str, Str{}));         // no candidates
    utassert(!str::ContainsCharAny(Str{}, StrL("abc"))); // empty subject
    int n = str::BufSet(Str(buf, dimof(buf)), str);
    utassert(n == len(buf) && str::Eq(Str(buf), str));
    n = str::BufSet(Str(buf, 6), str);
    utassert(n == 5 && str::Eq(Str(buf), StrL("a str")));

    str = str::Dup(Str(buf));
    utassert(str::Eq(str, Str(buf)));
    str::Free(str);
    str = str::Dup(Str(buf, 4));
    utassert(str::Eq(str, StrL("a st")));
    str::Free(str);
    str = fmt("%s", Str(buf));
    utassert(str::Eq(str, Str(buf)));
    str = fmt("%S", WStrL(L"a"
                          L"\x2019"
                          L"a.pdf"));
    utassert(str::Eq(str, StrL("a\xE2\x80\x99"
                               "a.pdf")));
    {
        Str str2;
        char* large = AllocArrayTemp<char>(2000);
        memset(large, 0x11, 1998);
        str2 = fmt("%s", Str(large));
        utassert(str::Eq(str2, Str(large)));
    }
    str = str::Join(Str(buf), Str(buf));
    utassert(len(str) == 2 * len(buf));
    str::Free(str);
    str = str::Join({}, StrL("ab"));
    utassert(str::Eq(str, StrL("ab")));
    str::Free(str);

    str::BufSet(Str(buf, dimof(buf)), StrL("abc\1efg\1"));
    Str bufStr(buf, 9);
    str::TransCharsInPlace(bufStr, StrL("ace"), StrL("ACE"));
    utassert(str::Eq(Str(buf), StrL("AbC\1Efg\1")));
    str::TransCharsInPlace(bufStr, StrL("\1"), StrL("\0"));
    utassert(str::Eq(Str(buf), StrL("AbC")) && str::Eq(Str(buf + 4), StrL("Efg")));
    str::TransCharsInPlace(bufStr, StrL(""), StrL(""));
    utassert(str::Eq(Str(buf), StrL("AbC")));

    str::BufSet(Str(buf, dimof(buf)), StrL("blogarapato"));
    int count = str::RemoveCharsInPlace(Str(buf), StrL("bo"));
    utassert(3 == count);
    utassert(str::Eq(Str(buf), StrL("lgarapat")));

    str::BufSet(Str(buf, dimof(buf)), StrL("one\r\ntwo\t\v\f\tthree"));
    count = str::NormalizeWSInPlace(Str(buf));
    utassert(4 == count);
    utassert(str::Eq(Str(buf), StrL("one two three")));

    str::BufSet(Str(buf, dimof(buf)), StrL(" one    two three "));
    count = str::NormalizeWSInPlace(Str(buf));
    utassert(5 == count);
    utassert(str::Eq(Str(buf), StrL("one two three")));

    count = str::NormalizeWSInPlace(Str(buf));
    utassert(0 == count);
    utassert(str::Eq(Str(buf), StrL("one two three")));

    {
        // NormalizeWSTemp: already-normalized input returns the same buffer (no copy)
        Str norm = StrL("one two three");
        TempStr r = str::NormalizeWSTemp(norm);
        utassert(r.s == norm.s);
        utassert(str::Eq(r, StrL("one two three")));
        // needs normalizing: returns a distinct temp copy, original untouched
        Str raw = StrL(" one\t\rtwo  three ");
        r = str::NormalizeWSTemp(raw);
        utassert(r.s != raw.s);
        utassert(str::Eq(r, StrL("one two three")));
        utassert(str::Eq(raw, StrL(" one\t\rtwo  three ")));
        // empty input
        utassert(len(str::NormalizeWSTemp(Str())) == 0);
    }

    {
        Str str2 = StrL("[Open(\"filename.pdf\",0,1,0)]");
        {
            uint u1 = 0;
            TempStr str1;
            Str end = str::Parse(str2, "[Open(\"%s\",%? 0,%u,0)]", &str1, &u1);
            utassert(!str::IsNull(end) && !end.s[0]);
            utassert(u1 == 1 && str::Eq(str1, StrL("filename.pdf")));
        }

        {
            uint u1 = 0;
            TempStr str1;
            Str end = str::Parse(str2, "[Open(\"%S\",0%?,%u,0)]", &str1, &u1);
            utassert(!str::IsNull(end) && !end.s[0]);
            utassert(u1 == 1 && str::Eq(str1, StrL("filename.pdf")));

            utassert(str::Parse(StrL("0xABCD"), "%x", &u1).s);
            utassert(u1 == 0xABCD);
            utassert(str::Parse(StrL("ABCD"), "%2x%S", &u1, &str1).s);
            utassert(u1 == 0xAB && str::Eq(str1, StrL("CD")));
        }
    }
    {
        int i1, i2;
        Str end = str::Parse(StrL("1, 2+3"), "%d,%d", &i1, &i2);
        utassert(!str::IsNull(end) && str::Eq(end, StrL("+3")));
        utassert(i1 == 1 && i2 == 2);
        end = str::Parse(end, "+3");
        utassert(!str::IsNull(end) && !end.s[0]);

        utassert(str::Parse(StrL(" -2"), "%d", &i1).s);
        utassert(i1 == -2);
        utassert(str::Parse(StrL(" 2"), " %u", &i1).s);
        utassert(i1 == 2);
        utassert(str::Parse(StrL("123-456"), "%3d%3d6", &i1, &i2).s);
        utassert(i1 == 123 && i2 == -45);
        utassert(!str::Parse(StrL("123"), "%4d", &i1).s);
        utassert(str::Parse(StrL("654"), "%3d", &i1).s);
        utassert(i1 == 654);
    }

    utassert(str::Parse(StrL("abc"), "abc%$").s);
    utassert(str::Parse(StrL("abc"), "a%?bc%?d%$").s);
    utassert(!str::Parse(StrL("abc"), "ab%$").s);
    utassert(str::Parse(StrL("a \r\n\t b"), "a%_b").s);
    utassert(str::Parse(StrL("ab"), "a%_b").s);
    utassert(!str::Parse(StrL("a,b"), "a%_b").s);
    utassert(str::Parse(StrL("a\tb"), "a% b").s);
    utassert(!str::Parse(StrL("a\r\nb"), "a% b").s);
    utassert(str::Parse(StrL("a\r\nb"), "a% %_b").s);
    utassert(!str::Parse(StrL("ab"), "a% b").s);
    utassert(str::IsNull(str::Parse(StrL("%+"), "+")) && str::IsNull(str::Parse(StrL("%+"), "%+")));

    utassert(str::Parse(Str(StrL("abcd").s, 3), "abc%$").s);
    utassert(str::Parse(Str(StrL("abc").s, 3), "a%?bc%?d%$").s);
    utassert(!str::Parse(Str(StrL("abcd").s, 3), "abcd").s);

    {
        Str str1 = StrL("string");
        utassert(str::Parse(Str(str1.s, 4), "str").s == str1.s + 3);

        float f1, f2;
        Str end = str::Parse(StrL("%1.23y -2e-3z"), "%%%fy%fz%$", &f1, &f2);
        utassert(!str::IsNull(end) && !end.s[0]);
        utassert(f1 == 1.23f && f2 == -2e-3f);
        f1 = 0;
        f2 = 0;
        Str end2 = str::Parse(Str(StrL("%1.23y -2e-3zlah").s, 13), "%%%fy%fz%$", &f1, &f2);
        utassert(!str::IsNull(end2) && len(end2) == 0);
        utassert(f1 == 1.23f && f2 == -2e-3f);
    }

    {
        TempStr str1;
        char c1;
        utassert(!str::Parse(StrL("no exclamation mark?"), "%s!", &str1).s);
        utassert(len(str1) == 0);
        utassert(str::Parse(StrL("xyz"), "x%cz", &c1).s);
        utassert(c1 == 'y');
        utassert(!str::Parse(StrL("leaks memory!?"), "%s!%$", &str1).s);
        utassert(str::Eq(str1, StrL("leaks memory")));
    }

    {
        TempStr str1;
        int i, j;
        float f;
        utassert(str::Parse(StrL("ansi string, -30-20 1.5%"), "%S,%d%?-%2u%f%%%$", &str1, &i, &j, &f).s);
        utassert(str::Eq(str1, StrL("ansi string")) && i == -30 && j == 20 && f == 1.5f);
    }

    {
        Str path = StrL(
            "M10 80 C 40 10, 65\r\n10,\t95\t80 S 150 150, 180 80\nA 45 45, 0, 1, 0, 125 125\nA 1 2 3\n0\n1\n20  -20");
        float f[6];
        int b[2];
        Str s = str::Parse(path, "M%f%_%f", &f[0], &f[1]);
        utassert(!str::IsNull(s) && f[0] == 10 && f[1] == 80);
        s = str::Parse(Str(s.s + 1), "C%f%_%f,%f%_%f,%f%_%f", &f[0], &f[1], &f[2], &f[3], &f[4], &f[5]);
        utassert(!str::IsNull(s) && f[0] == 40 && f[1] == 10 && f[2] == 65 && f[3] == 10 && f[4] == 95 && f[5] == 80);
        s = str::Parse(Str(s.s + 1), "S%f%_%f,%f%_%f", &f[0], &f[1], &f[2], &f[3], &f[4]);
        utassert(!str::IsNull(s) && f[0] == 150 && f[1] == 150 && f[2] == 180 && f[3] == 80);
        s = str::Parse(Str(s.s + 1), "A%f%_%f%?,%f%?,%d%?,%d%?,%f%_%f", &f[0], &f[1], &f[2], &b[0], &b[1], &f[4],
                       &f[5]);
        utassert(!str::IsNull(s) && f[0] == 45 && f[1] == 45 && f[2] == 0 && b[0] == 1 && b[1] == 0 && f[4] == 125 &&
                 f[5] == 125);
        s = str::Parse(Str(s.s + 1), "A%f%_%f%?,%f%?,%d%?,%d%?,%f%_%f", &f[0], &f[1], &f[2], &b[0], &b[1], &f[4],
                       &f[5]);
        utassert(!str::IsNull(s) && f[0] == 1 && f[1] == 2 && f[2] == 3 && b[0] == 0 && b[1] == 1 && f[4] == 20 &&
                 f[5] == -20);
    }

    utassert(str::IsDigit('0') && str::IsDigit(TEXT('5')) && str::IsDigit(L'9'));
    utassert(!str::IsDigit('\xB2'));
    // digits of other scripts are no digits: callers compute c - '0'
    utassert(wstr::IsDigit('0') && wstr::IsDigit('9') && !wstr::IsDigit(0xB2) && !wstr::IsDigit(0x0660));

    utassert(str::CmpNatural(StrL(".hg"), StrL("2.pdf")) < 0);
    utassert(str::CmpNatural(StrL("100.pdf"), StrL("2.pdf")) > 0);
    utassert(str::CmpNatural(StrL("2.pdf"), StrL("zzz")) < 0);
    utassert(str::CmpNatural(StrL("abc"), StrL(".svn")) > 0);
    utassert(str::CmpNatural(StrL("ab0200"), StrL("AB333")) < 0);
    utassert(str::CmpNatural(StrL("a b"), StrL("a  c")) < 0);
    // base name of "D:\" is empty
    utassert(str::CmpNatural(Str{}, StrL(".pdf")) < 0);
    utassert(str::CmpNatural(StrL("a.pdf"), StrL("")) > 0);
    utassert(str::CmpNatural(Str{}, Str{}) == 0);

#if OS_WIN
// base/Base.h defines LOCALE_INVARIANT as a constant outside Windows
#ifndef LOCALE_INVARIANT
#define LOCALE_INVARIANT (MAKELCID(MAKELANGID(LANG_INVARIANT, SUBLANG_NEUTRAL), SORT_DEFAULT))
#endif
#endif

    // clang-format off
    struct {
        size_t number;
        Str result;
    } formatNumData[] = {
        {1, StrL("1")},
        {12, StrL("12")},
        {123, StrL("123")},
        {1234, StrL("1,234")},
        {12345, StrL("12,345")},
        {123456, StrL("123,456")},
        {1234567, StrL("1,234,567")},
        {12345678, StrL("12,345,678")},
    };
    // clang-format on

    for (int i = 0; i < dimof(formatNumData); i++) {
        TempStr tmp = str::FormatNumWithThousandSepTemp((i64)formatNumData[i].number, LOCALE_INVARIANT);
        utassert(str::Eq(tmp, formatNumData[i].result));
    }

    // clang-format off
    struct {
        double number;
        Str result;
    } formatFloatData[] = {
        {1, StrL("1.0")},
        {1.2, StrL("1.2")},
        {1.23, StrL("1.23")},
        {1.234, StrL("1.23")},
        {12.345, StrL("12.35")},
        {123.456, StrL("123.46")},
        {1234.5678, StrL("1,234.57")},
    };
    // clang-format on

    for (int i = 0; i < dimof(formatFloatData); i++) {
        TempStr tmp = str::FormatFloatWithThousandSepTemp(formatFloatData[i].number, LOCALE_INVARIANT);
        utassert(str::Eq(tmp, formatFloatData[i].result));
    }

    {
        char str1[] = "aAbBcC... 1-9";
        str::ToLowerInPlace(Str(str1));
        utassert(str::Eq(Str(str1), StrL("aabbcc... 1-9")));
    }

    // clang-format off
    struct {
        int number;
        Str result;
    } formatRomanData[] = {
        {1, StrL("I")},
        {3, StrL("III")},
        {6, StrL("VI")},
        {14, StrL("XIV")},
        {49, StrL("XLIX")},
        {176, StrL("CLXXVI")},
        {499, StrL("CDXCIX")},
        {1666, StrL("MDCLXVI")},
        {2011, StrL("MMXI")},
        {12345, StrL("MMMMMMMMMMMMCCCXLV")},
        {0, {}},
        {-133, {}},
    };
    // clang-format on

    for (int i = 0; i < dimof(formatRomanData); i++) {
        TempStr tmp = str::FormatRomanNumeralTemp(formatRomanData[i].number);
        utassert(str::Eq(tmp, formatRomanData[i].result));
    }

    {
        int trimmed;
        Str s = str::Dup(StrL(""));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Both);
        utassert(trimmed == 0);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Right);
        utassert(trimmed == 0);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Left);
        utassert(trimmed == 0);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));

        str::ReplaceWithCopy(&s, StrL("  \n\t  "));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Both);
        utassert(trimmed == 6);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));

        str::ReplaceWithCopy(&s, StrL("  \n\t  "));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Right);
        utassert(trimmed == 6);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));

        str::ReplaceWithCopy(&s, StrL("  \n\t  "));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Left);
        utassert(trimmed == 6);
        utassert(len(s) == 0);
        utassert(str::Eq(s, StrL("")));

        str::ReplaceWithCopy(&s, StrL("  lola"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Both);
        utassert(trimmed == 2);
        utassert(s.len == 4);
        utassert(str::Eq(s, StrL("lola")));

        str::ReplaceWithCopy(&s, StrL("  lola"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Left);
        utassert(trimmed == 2);
        utassert(s.len == 4);
        utassert(str::Eq(s, StrL("lola")));

        str::ReplaceWithCopy(&s, StrL("  lola"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Right);
        utassert(trimmed == 0);
        utassert(s.len == 6);
        utassert(str::Eq(s, StrL("  lola")));

        str::ReplaceWithCopy(&s, StrL("lola\r\t"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Both);
        utassert(trimmed == 2);
        utassert(s.len == 4);
        utassert(str::Eq(s, StrL("lola")));

        str::ReplaceWithCopy(&s, StrL("lola\r\t"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Right);
        utassert(trimmed == 2);
        utassert(s.len == 4);
        utassert(str::Eq(s, StrL("lola")));

        str::ReplaceWithCopy(&s, StrL("lola\r\t"));
        trimmed = str::TrimWSInPlace(s, str::TrimOpt::Left);
        utassert(trimmed == 0);
        utassert(s.len == 6);
        utassert(str::Eq(s, StrL("lola\r\t")));

        str::Free(s);
    }

    {
        TempStr tmp = strconv::ToMultiByteTemp(StrL("abc"), 9876, 123456);
        utassert(len(tmp) == 0);
    }
    {
        Str tmp = strconv::WStrToCodePage(98765, L"abc");
        utassert(len(tmp) == 0);
    }
    {
        TempWStr tmp = strconv::StrCPToWStrTemp(StrL("abc"), 12345);
        utassert(len(tmp) == 0);
    }

    {
        const char cp1251[] = {'\xcf', '\xf0', '\xe8', '\xe2', '\xe5', '\xf2'};
        TempStr utf8 = strconv::ToMultiByteTemp(Str((char*)cp1251, dimof(cp1251)), 1251, CP_UTF8);
        utassert(str::Eq(utf8, StrL("Привет")));
        TempWStr wide = strconv::StrCPToWStrTemp(Str((char*)cp1251, dimof(cp1251)), 1251);
        utassert(wstr::Eq(wide, WStrL(L"Привет")));
        Str roundTrip = strconv::WStrToCodePage(1251, wide);
        utassert(str::Eq(roundTrip, Str((char*)cp1251, dimof(cp1251))));
        str::Free(roundTrip);
    }

    {
        const char cp1252[] = {'\x80', ' ', '\x93', 'x', '\x94'};
        TempStr utf8 = strconv::ToMultiByteTemp(Str((char*)cp1252, dimof(cp1252)), 1252, CP_UTF8);
        utassert(str::Eq(utf8, StrL("€ “x”")));
    }

    {
        const char cp932[] = {'\x82', '\xb1', '\x82', '\xf1', '\x82', '\xc9', '\x82', '\xbf', '\x82', '\xcd'};
        TempStr utf8 = strconv::ToMultiByteTemp(Str((char*)cp932, dimof(cp932)), 932, CP_UTF8);
        utassert(str::Eq(utf8, StrL("こんにちは")));
    }

    {
        // libarchive sets LC_CTYPE to the user locale. On macOS that makes
        // isspace(0xA0) true; IsWs is the C-locale ASCII set.
        const char* cur = setlocale(LC_CTYPE, nullptr);
        TempStr saved = str::DupTemp(cur ? Str(cur) : StrL("C"));
        setlocale(LC_CTYPE, "C");
        for (int c = 0x00; c < 0x100; c++) {
            utassert(!!isspace((u8)c) == str::IsWs((char)c));
        }
        setlocale(LC_CTYPE, CStrTemp(saved));
    }

    {
        // the sets of iswalpha(), iswupper(), iswlower(), iswalnum() and
        // IsCharAlphaNumericW() on Windows, on every platform: their size and a hash of their members
        auto check = [](bool (*isIn)(int), int wantCount, u32 wantHash) {
            int count = 0;
            u32 hash = 2166136261u;
            for (int c = 0; c < 0x10000; c++) {
                if (isIn(c)) {
                    count++;
                    hash = (hash ^ (u32)c) * 16777619u;
                }
            }
            utassert(count == wantCount);
            utassert(hash == wantHash);
        };
        check([](int c) { return wstr::IsAlpha((WCHAR)c); }, 47717, 0xdacfdd48);
        check([](int c) { return wstr::IsUpper((WCHAR)c); }, 968, 0xf97e8435);
        check([](int c) { return wstr::IsLower((WCHAR)c); }, 1247, 0x67df976a);
        check([](int c) { return wstr::IsAlNum((WCHAR)c); }, 48030, 0xb0c5a701);
        check(IsAlNumW, 47768, 0x5cca0503);
        utassert(!IsAlNumW(-1) && !IsAlNumW(0x10041));
    }

    {
        // likewise the characters CharLowerW() changes, each with its lowercase
        int nChanged = 0;
        u32 hash = 2166136261u;
        for (int c = 0; c < 0x10000; c++) {
            int lower = WCharToLower((wchar_t)c);
            if (lower != c) {
                nChanged++;
                hash = (hash ^ (u32)c) * 16777619u;
                hash = (hash ^ (u32)lower) * 16777619u;
            }
        }
        utassert(nChanged == 974);
        utassert(hash == 0xc5fc6fd8);
    }

    {
        // the same set on every platform, in any locale
        const WCHAR spaces[] = {0x09,   0x0a,   0x0b,   0x0c,   0x0d,   0x20,   0x85,   0xa0,   0x1680,
                                0x180e, 0x2000, 0x2001, 0x2002, 0x2003, 0x2004, 0x2005, 0x2006, 0x2007,
                                0x2008, 0x2009, 0x200a, 0x2028, 0x2029, 0x202f, 0x205f, 0x3000};
        int next = 0;
        for (int c = 0; c < 0x10000; c++) {
            bool expected = next < dimofi(spaces) && spaces[next] == (WCHAR)c;
            utassert(wstr::IsWs((WCHAR)c) == expected);
            next += expected ? 1 : 0;
        }
        utassert(next == dimofi(spaces));
    }

    CountWordsTest();
    strStrTest();
    wstrBuilderTest();
    StrIsDigitTest();
    StrReplaceTest();
    StrSeqTest();
    StrSeqNumTest();
    StrUrlExtractTest();
    StrFindITest();
    StrCutTest();
    StrNextLineTest();
    StrTrimWsTest();
    StrNormalizeNewlinesToLFInPlaceTest();
    StrNormalizeNewlinesViewTest();
    Utf16ToUtf8Test();
    StrLFToCRLFTempTest();
    StrStartsWithTest();
    // ParseUntilTest();
}
