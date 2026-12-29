/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
// The content stream tokenizer of the page content editor. Finding and
// rewriting elements needs a document and is tested through the control
// command TestContentEdit.
#include "base/Base.h"

#include <mupdf/fitz.h>
#include <mupdf/ucdn.h>

#include "PdfContentEdit.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

static bool Tokenize(fz_context* ctx, const char* data, Vec<PdfOp>& ops) {
    return PdfContentTokenize(ctx, Str(data), ops);
}

static void TestOpKinds() {
    utassert(PdfContentOpKind("q") == PdfOpKind::q);
    utassert(PdfContentOpKind("Q") == PdfOpKind::Q);
    utassert(PdfContentOpKind("cm") == PdfOpKind::cm);
    utassert(PdfContentOpKind("T*") == PdfOpKind::TStar);
    utassert(PdfContentOpKind("'") == PdfOpKind::Quote);
    utassert(PdfContentOpKind("\"") == PdfOpKind::DQuote);
    utassert(PdfContentOpKind("re") == PdfOpKind::PathCons);
    utassert(PdfContentOpKind("f*") == PdfOpKind::PathPaint);
    utassert(PdfContentOpKind("n") == PdfOpKind::PathEnd);
    utassert(PdfContentOpKind("W*") == PdfOpKind::Clip);
    utassert(PdfContentOpKind("Do") == PdfOpKind::Do);
    utassert(PdfContentOpKind("BI") == PdfOpKind::BI);
    utassert(PdfContentOpKind("sh") == PdfOpKind::sh);
    // not an op we track, and not a prefix match
    utassert(PdfContentOpKind("rg") == PdfOpKind::Other);
    utassert(PdfContentOpKind("qq") == PdfOpKind::Other);
    utassert(PdfContentOpKind("") == PdfOpKind::Other);
}

static void TestFormatNum() {
    char s[64];
    PdfContentFormatNum(1.0f, s);
    utassert(strcmp(s, "1") == 0);
    PdfContentFormatNum(-2.5f, s);
    utassert(strcmp(s, "-2.5") == 0);
    PdfContentFormatNum(0.1234567f, s);
    utassert(strcmp(s, "0.1235") == 0);
    // no exponents, however tiny or large
    PdfContentFormatNum(1e-10f, s);
    utassert(strcmp(s, "0") == 0);
    PdfContentFormatNum(-1e-10f, s);
    utassert(strcmp(s, "0") == 0);
    PdfContentFormatNum(123456.0f, s);
    utassert(strcmp(s, "123456") == 0);
    PdfContentFormatNum(1e7f, s);
    utassert(strcmp(s, "10000000") == 0);
    PdfContentFormatNum(100.0f, s);
    utassert(strcmp(s, "100") == 0);
}

static void TestTokenizeBasics(fz_context* ctx) {
    // operands are kept per op: the last numbers and the last name
    const char* data = "q 1 0 0 1 10.5 -20 cm /F1 12 Tf BT 100 200 Td (Hi) Tj ET Q";
    Vec<PdfOp> ops;
    utassert(Tokenize(ctx, data, ops));
    utassert(len(ops) == 8);
    utassert(ops[0].kind == PdfOpKind::q);
    utassert(ops[1].kind == PdfOpKind::cm);
    utassert(ops[1].nNums == 6);
    utassert(ops[1].nums[4] == 10.5f && ops[1].nums[5] == -20.0f);
    utassert(ops[2].kind == PdfOpKind::Tf);
    utassert(strcmp(ops[2].name, "F1") == 0);
    utassert(ops[2].nums[ops[2].nNums - 1] == 12.0f);
    utassert(ops[3].kind == PdfOpKind::BT);
    utassert(ops[4].kind == PdfOpKind::Td);
    utassert(ops[4].nNums == 2 && ops[4].nums[0] == 100.0f && ops[4].nums[1] == 200.0f);
    utassert(ops[5].kind == PdfOpKind::Tj);
    utassert(ops[6].kind == PdfOpKind::ET);
    utassert(ops[7].kind == PdfOpKind::Q);
    // ops' ends run in order and the last one is the end of the data
    for (int i = 1; i < len(ops); i++) {
        utassert(ops[i].end > ops[i - 1].end);
    }
    utassert(ops[7].end == (int)strlen(data));

    // operands do not leak into the next op
    Vec<PdfOp> ops2;
    utassert(Tokenize(ctx, "1 2 m 3 l S", ops2));
    utassert(len(ops2) == 3);
    utassert(ops2[0].nNums == 2);
    utassert(ops2[1].nNums == 1 && ops2[1].nums[0] == 3.0f);
    utassert(ops2[2].kind == PdfOpKind::PathPaint && ops2[2].nNums == 0);

    // nothing at all
    Vec<PdfOp> none;
    utassert(Tokenize(ctx, "", none));
    utassert(len(none) == 0);
    Vec<PdfOp> white;
    utassert(Tokenize(ctx, " \n\r\t ", white));
    utassert(len(white) == 0);
}

static void TestTokenizeStrings(fz_context* ctx) {
    // keywords inside strings, parens nested and escaped, are not ops
    Vec<PdfOp> ops;
    utassert(Tokenize(ctx, "BT (a Q q ET) Tj (b \\) ET \\( c) Tj ((x) y) Tj ET", ops));
    utassert(len(ops) == 5);
    utassert(ops[0].kind == PdfOpKind::BT);
    utassert(ops[1].kind == PdfOpKind::Tj);
    utassert(ops[2].kind == PdfOpKind::Tj);
    utassert(ops[3].kind == PdfOpKind::Tj);
    utassert(ops[4].kind == PdfOpKind::ET);

    // octal escapes, line continuations
    Vec<PdfOp> esc;
    utassert(Tokenize(ctx, "(\\101\\\n B\\\\) Tj (\\\\) Tj", esc));
    utassert(len(esc) == 2);
    utassert(esc[0].kind == PdfOpKind::Tj && esc[1].kind == PdfOpKind::Tj);

    // hex strings, also inside a TJ array, with white space and odd length
    Vec<PdfOp> hex;
    utassert(Tokenize(ctx, "<48 65 6C6C6F> Tj [<0041> -20 (B) 10 <43 4>] TJ", hex));
    utassert(len(hex) == 2);
    utassert(hex[0].kind == PdfOpKind::Tj);
    utassert(hex[1].kind == PdfOpKind::TJ);

    // a string that looks like op text next to a real op
    Vec<PdfOp> adj;
    utassert(Tokenize(ctx, "(Q)Tj(q)Tj", adj));
    utassert(len(adj) == 2);
}

static void TestTokenizeLongStrings(fz_context* ctx) {
    // Exercise the inline buffer boundary and repeated growth. The following
    // operators and their byte offsets must still be usable by the editor.
    for (int n : {255, 256, 257, 1024, 65535, 65536, 65537, 70000}) {
        str::Builder data;
        data.Append(StrL("BT ("));
        for (int i = 0; i < n; i++) {
            data.AppendChar('a');
        }
        data.Append(StrL(") Tj ET"));
        Vec<PdfOp> ops;
        utassert(PdfContentTokenize(ctx, ToStr(data), ops));
        utassert(len(ops) == 3);
        if (len(ops) == 3) {
            utassert(ops[0].kind == PdfOpKind::BT);
            utassert(ops[1].kind == PdfOpKind::Tj && ops[1].end == n + 8);
            utassert(ops[2].kind == PdfOpKind::ET && ops[2].end == len(data));
        }
    }
}

static void TestTokenizeComments(fz_context* ctx) {
    Vec<PdfOp> ops;
    utassert(Tokenize(ctx, "q % Q Q Q (\n1 0 0 1 5 6 cm % trailing )\nQ", ops));
    utassert(len(ops) == 3);
    utassert(ops[0].kind == PdfOpKind::q);
    utassert(ops[1].kind == PdfOpKind::cm && ops[1].nNums == 6);
    utassert(ops[2].kind == PdfOpKind::Q);
}

static void TestTokenizeInlineImage(fz_context* ctx) {
    // the data is raw bytes: it can hold "EI", "Q" and parens
    const char* data =
        "q 10 0 0 10 5 5 cm BI /W 2 /H 2 /BPC 8 /CS /G ID \x01(EI)Q\xff EI Q\n"
        "BT /F1 9 Tf (after) Tj ET";
    Vec<PdfOp> ops;
    utassert(Tokenize(ctx, data, ops));
    // q cm BI Q BT Tf Tj ET
    utassert(len(ops) == 8);
    utassert(ops[0].kind == PdfOpKind::q);
    utassert(ops[1].kind == PdfOpKind::cm);
    utassert(ops[2].kind == PdfOpKind::BI);
    // BI's op ends after the data: the next op is what follows EI
    const char* afterEI = strstr(data, "EI Q");
    utassert(afterEI != nullptr);
    utassert(ops[2].end >= (int)(afterEI - data) + 2);
    utassert(ops[3].kind == PdfOpKind::Q);
    utassert(ops[4].kind == PdfOpKind::BT);
    utassert(ops[5].kind == PdfOpKind::Tf);
    utassert(ops[6].kind == PdfOpKind::Tj);
    utassert(ops[7].kind == PdfOpKind::ET);

    // two inline images in a row
    Vec<PdfOp> two;
    utassert(Tokenize(ctx, "BI /W 1 /H 1 /BPC 8 /CS /G ID \x7f EI BI /W 1 /H 1 /BPC 8 /CS /G ID \x80 EI", two));
    utassert(len(two) == 2);
    utassert(two[0].kind == PdfOpKind::BI && two[1].kind == PdfOpKind::BI);
}

static void TestTokenizeNumbers(fz_context* ctx) {
    // reals in all the forms the spec allows
    Vec<PdfOp> ops;
    utassert(Tokenize(ctx, ".5 -.25 +3 4. 0 0 re", ops));
    utassert(len(ops) == 1);
    utassert(ops[0].kind == PdfOpKind::PathCons);
    // only the last six numbers are kept
    utassert(ops[0].nNums == 6);
    utassert(ops[0].nums[0] == 0.5f);
    utassert(ops[0].nums[1] == -0.25f);
    utassert(ops[0].nums[2] == 3.0f);
    utassert(ops[0].nums[3] == 4.0f);

    Vec<PdfOp> many;
    utassert(Tokenize(ctx, "1 2 3 4 5 6 7 8 cm", many));
    utassert(len(many) == 1);
    utassert(many[0].nNums == 6);
    utassert(many[0].nums[0] == 3.0f && many[0].nums[5] == 8.0f);
}

// The script fallback font belongs to the context's cache: the font handed to
// the caller (who drops it) must carry its own reference, or the drop frees the
// cached font and the next retype and fz_drop_context use it
// (crash 2026-12-21-09-12-0536)
static void TestFallbackFontOwnership(fz_context* ctx) {
    const int runes[] = {0x0E2A, 0x0E27, 0x0E31, 0x0E2A, 0x0E14, 0x0E35}; // Thai, not in Arial
    fz_font* font = PdfContentLoadFontForRunes(ctx, false, runes, (int)dimof(runes));
    if (!font) {
        return;
    }
    fz_font* cached = fz_load_fallback_font(ctx, UCDN_SCRIPT_THAI, FZ_LANG_UNSET, 0, 0, 0);
    if (font == cached) {
        utassert(font->refs >= 2);
    }
    fz_drop_font(ctx, font);
}

void PdfContentEdit_UnitTests() {
    TestOpKinds();
    TestFormatNum();
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    utassert(ctx != nullptr);
    if (!ctx) {
        return;
    }
    TestTokenizeBasics(ctx);
    TestTokenizeStrings(ctx);
    TestTokenizeLongStrings(ctx);
    TestTokenizeComments(ctx);
    TestTokenizeInlineImage(ctx);
    TestTokenizeNumbers(ctx);
    TestFallbackFontOwnership(ctx);
    fz_drop_context(ctx);
}
