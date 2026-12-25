
/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"

#include "gui/UIModels.h"

#include "DocProperties.h"
#include "EngineBase.h"

Kind kindPageElementDest = "dest";
Kind kindPageElementImage = "image";
Kind kindPageElementComment = "comment";

Kind kindDestinationNone = "none";
Kind kindDestinationScrollTo = "scrollTo";
Kind kindDestinationLaunchURL = "launchURL";
Kind kindDestinationLaunchEmbedded = "launchEmbedded";
Kind kindDestinationAttachment = "launchAttachment";
Kind kindDestinationLaunchFile = "launchFile";
Kind kindDestinationDjVu = "destinationDjVu";
Kind kindDestinationMupdf = "destinationMupdf";
Kind kindDestinationJsMenu = "jsMenu";

bool IsExternalUrl(Str url) {
    return str::StartsWithI(url, StrL("http://")) || str::StartsWithI(url, StrL("https://")) ||
           str::StartsWithI(url, StrL("mailto:"));
}

static void EnsurePageText(PageText* pageText) {
    if (pageText->text) {
        if (pageText->nCodepoints == 0) {
            pageText->nCodepoints = Utf8CodepointCount(pageText->text);
        }
        return;
    }
    // TakeStr()/Vec::Take() can allocate backing storage even for empty pages.
    FreePageText(pageText);
}

void FreePageText(PageText* pageText) {
    str::Free(pageText->text);
    free((void*)pageText->coords);
    free((void*)pageText->quads);
    *pageText = {};
}

PageDestination::~PageDestination() {
    str::Free(value);
    str::Free(name);
}

// string value associated with the destination (e.g. a path or a URL)
Str PageDestination::GetValue() {
    return value;
}

// the name of this destination (reverses EngineBase::GetNamedDest) or nullptr
// (mainly applicable for links of type "LaunchFile" to PDF documents)
Str PageDestination::GetName() {
    return name;
}

static void SkipJsWs(const char*& p, const char* end) {
    while (p < end && str::IsWs(*p)) {
        p++;
    }
}

static bool IsJsIdentStart(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '$';
}

static bool IsJsIdentChar(char c) {
    return IsJsIdentStart(c) || (c >= '0' && c <= '9');
}

static bool IsJsReservedCallName(Str ident) {
    static constexpr SeqStrings keywords =
        "function\0if\0for\0while\0switch\0catch\0with\0return\0"
        "typeof\0void\0delete\0new\0throw\0else\0do\0try\0";
    return SeqStrIndex(keywords, ident) >= 0;
}

// Decode one JS '...' or "..." string at p. Advances p past the closing quote.
static bool ParseJsQuotedString(const char*& p, const char* end, str::Builder& b) {
    if (p >= end || (*p != '"' && *p != '\'')) {
        return false;
    }
    char quote = *p++;
    while (p < end && *p != quote) {
        char c = *p++;
        if (c != '\\') {
            b.AppendChar(c);
            continue;
        }
        if (p >= end) {
            break;
        }
        char e = *p++;
        static const Str kEscapeChars = StrL("nrtbfv0");
        static const Str kEscapeValues = StrL("\n\r\t\b\f\v\0");
        int escapeIdx = str::IndexOfChar(kEscapeChars, e);
        if (escapeIdx >= 0) {
            b.AppendChar(kEscapeValues.s[escapeIdx]);
            continue;
        }
        if (e != 'x' && e != 'u') {
            b.AppendChar(e);
            continue;
        }
        int digits = e == 'x' ? 2 : 4;
        if (end - p < digits) {
            b.AppendChar(e);
            continue;
        }
        int cp = 0;
        int i = 0;
        for (; i < digits; i++) {
            int h = str::HexDigitVal(p[i]);
            if (h < 0) {
                break;
            }
            cp = (cp << 4) | h;
        }
        if (i != digits) {
            b.AppendChar(e);
            continue;
        }
        p += digits;
        // \xNN is U+00NN, like \u00NN: >= 0x80 needs 2 UTF-8 bytes
        char utf8[4];
        int off = 0;
        str::Utf8Encode(utf8, off, cp);
        b.Append(Str(utf8, off));
    }
    if (p >= end || *p != quote) {
        return false;
    }
    p++;
    return true;
}

// Menu entries up to `close`: a string is an item at `level`; an array is a
// submenu, its first string the title and the rest its items (issue #3940):
// popUpMenu('A', ['Sub', 'B', 'C']) => A(0) Sub(0) B(1) C(1)
static void ParseJsMenuEntries(const char*& p, const char* end, char close, int level, StrVec& items,
                               Vec<int>& levels) {
    constexpr int kMaxJsMenuDepth = 32;
    if (level > kMaxJsMenuDepth) {
        p = end;
        return;
    }
    while (p < end) {
        SkipJsWs(p, end);
        if (p >= end) {
            return;
        }
        if (*p == close) {
            p++;
            return;
        }
        if (*p == '"' || *p == '\'') {
            str::Builder item;
            if (!ParseJsQuotedString(p, end, item)) {
                p = end;
                return;
            }
            items.Append(ToStr(item));
            VecAppend(levels, level);
            continue;
        }
        if (*p != '[') {
            p++;
            continue;
        }
        p++;
        SkipJsWs(p, end);
        int itemsLevel = level;
        if (p < end && (*p == '"' || *p == '\'')) {
            str::Builder title;
            if (!ParseJsQuotedString(p, end, title)) {
                p = end;
                return;
            }
            items.Append(ToStr(title));
            VecAppend(levels, level);
            itemsLevel = level + 1;
        }
        ParseJsMenuEntries(p, end, ']', itemsLevel, items, levels);
    }
}

// Collect the items of app.popUpMenu(...) / app.popUpMenuEx(...) and their
// submenu depth; levels is left empty when there are no submenus.
bool ParseJsPopUpMenuItems(Str js, StrVec& items, Vec<int>& levels) {
    const Str menuCall = StrL("popUpMenu");
    int idx = str::IndexOf(js, menuCall);
    if (idx < 0) {
        return false;
    }
    const char* p = js.s + idx + len(menuCall);
    const char* end = js.s + len(js);
    if (p + 2 <= end && p[0] == 'E' && p[1] == 'x') {
        p += 2;
    }
    SkipJsWs(p, end);
    if (p >= end || *p != '(') {
        return false;
    }
    p++;
    ParseJsMenuEntries(p, end, ')', 0, items, levels);
    bool hasSubmenu = false;
    for (int level : levels) {
        hasSubmenu |= level > 0;
    }
    if (!hasSubmenu) {
        VecReset(levels);
    }
    return len(items) > 0;
}

// KiCad: ShM([["Reference = U1"], ["Datasheet = <url>", "<url>"], ...]). Each
// inner array's first string is a menu item, the second what picking it returns.
bool ParseJsMenuCallItems(Str js, StrVec& items, StrVec& returns) {
    Str name = ExtractJsCallName(js);
    if (len(name) == 0) {
        return false;
    }
    const char* p = name.s + len(name);
    const char* end = js.s + len(js);
    SkipJsWs(p, end);
    if (p >= end || *p != '(') {
        return false;
    }
    p++;
    SkipJsWs(p, end);
    if (p >= end || *p != '[') {
        return false;
    }
    p++;

    while (p < end) {
        SkipJsWs(p, end);
        if (p < end && *p == ',') {
            p++;
            continue;
        }
        if (p >= end || *p != '[') {
            break;
        }

        // one [item, return] entry
        p++;
        str::Builder item;
        str::Builder ret;
        int nStrings = 0;
        while (p < end && *p != ']') {
            if (*p != '"' && *p != '\'') {
                p++;
                continue;
            }
            str::Builder ignored;
            str::Builder& b = nStrings == 0 ? item : (nStrings == 1 ? ret : ignored);
            if (!ParseJsQuotedString(p, end, b)) {
                return false;
            }
            nStrings++;
        }
        if (p >= end) {
            return false;
        }
        p++;
        if (nStrings == 0) {
            continue;
        }
        items.Append(ToStr(item));
        returns.Append(ToStr(ret));
    }
    return len(items) > 0;
}

// true when js defines function `name` and shows a popUpMenu
bool JsDefinesMenuFunction(Str js, Str name) {
    if (len(name) == 0 || str::IndexOf(js, StrL("popUpMenu")) < 0) {
        return false;
    }
    TempStr needle = fmt("function %s", name);
    const char* end = js.s + len(js);
    int idx = str::IndexOf(js, needle);
    while (idx >= 0) {
        const char* p = js.s + idx + len(needle);
        if (p >= end || !IsJsIdentChar(*p)) {
            return true;
        }
        int next = str::IndexOf(Str(p, (int)(end - p)), needle);
        idx = next < 0 ? -1 : (int)(p - js.s) + next;
    }
    return false;
}

// Xpedition: var t = ['Symbol :', 'Property :', 'Push Schematic', ...], the
// string table its menu builder _b._c() indexes into
bool ParseXpeditionStrings(Str docJs, StrVec& strings) {
    if (str::IndexOf(docJs, StrL("popUpMenu")) < 0 || str::IndexOf(docJs, StrL("_c")) < 0) {
        return false;
    }
    int idx = str::IndexOf(docJs, StrL("var t"));
    if (idx < 0) {
        return false;
    }
    const char* p = docJs.s + idx + 5;
    const char* end = docJs.s + len(docJs);
    if (p < end && IsJsIdentChar(*p)) {
        return false;
    }
    SkipJsWs(p, end);
    if (p >= end || *p != '=') {
        return false;
    }
    p++;
    SkipJsWs(p, end);
    if (p >= end || *p != '[') {
        return false;
    }
    p++;

    while (p < end) {
        SkipJsWs(p, end);
        if (p < end && *p == ',') {
            p++;
            continue;
        }
        if (p >= end || *p == ']') {
            break;
        }
        str::Builder s;
        if (!ParseJsQuotedString(p, end, s)) {
            return false;
        }
        strings.Append(ToStr(s));
    }
    return p < end && len(strings) > 0;
}

// One entry of an Xpedition index array: 3, or a pair [6, 7]
struct XpEntry {
    int a = -1;
    int b = -1;
};

// An argument of _b._c(): an index array, or a scalar ('', '1', 3)
struct XpArg {
    bool isArray = false;
    Str scalar;
    Vec<XpEntry> entries;
};

// a JS number, or a quoted one ('7')
static bool ParseJsInt(const char*& p, const char* end, int& out) {
    SkipJsWs(p, end);
    if (p < end && (*p == '"' || *p == '\'')) {
        str::Builder b;
        if (!ParseJsQuotedString(p, end, b)) {
            return false;
        }
        Str s = ToStr(b);
        if (len(s) == 0 || !str::IsDigit(s.s[0])) {
            return false;
        }
        out = ParseInt(s);
        return true;
    }
    if (p >= end || !str::IsDigit(*p)) {
        return false;
    }
    out = 0;
    while (p < end && str::IsDigit(*p)) {
        out = out * 10 + (*p - '0');
        p++;
    }
    return true;
}

// [3, [6, 7], ...]
static bool ParseXpEntries(const char*& p, const char* end, Vec<XpEntry>& entries) {
    if (p >= end || *p != '[') {
        return false;
    }
    p++;
    while (p < end) {
        SkipJsWs(p, end);
        if (p < end && *p == ',') {
            p++;
            continue;
        }
        if (p < end && *p == ']') {
            p++;
            return true;
        }
        XpEntry e;
        if (p < end && *p == '[') {
            // a pair: [key, value]
            p++;
            if (!ParseJsInt(p, end, e.a)) {
                return false;
            }
            SkipJsWs(p, end);
            if (p >= end || *p != ',') {
                return false;
            }
            p++;
            if (!ParseJsInt(p, end, e.b)) {
                return false;
            }
            SkipJsWs(p, end);
            if (p >= end || *p != ']') {
                return false;
            }
            p++;
        } else if (!ParseJsInt(p, end, e.a)) {
            return false;
        }
        VecAppend(entries, e);
    }
    return false;
}

// a literal at p: [..], '..' or a number
static bool ParseXpLiteral(const char*& p, const char* end, XpArg& arg) {
    SkipJsWs(p, end);
    if (p >= end) {
        return false;
    }
    if (*p == '[') {
        arg.isArray = true;
        return ParseXpEntries(p, end, arg.entries);
    }
    const char* start = p;
    if (*p == '"' || *p == '\'') {
        str::Builder ignored;
        if (!ParseJsQuotedString(p, end, ignored)) {
            return false;
        }
        // the text between the quotes; the string table holds no escapes we need
        arg.scalar = Str((char*)start + 1, (int)(p - start) - 2);
        return true;
    }
    while (p < end && str::IsDigit(*p)) {
        p++;
    }
    arg.scalar = Str((char*)start, (int)(p - start));
    return p > start;
}

// the value of `var <name> = <literal>` in js
static bool ParseXpVar(Str js, Str name, XpArg& arg) {
    TempStr needle = fmt("var %s", name);
    const char* end = js.s + len(js);
    int idx = str::IndexOf(js, needle);
    while (idx >= 0) {
        const char* p = js.s + idx + len(needle);
        SkipJsWs(p, end);
        if (p < end && *p == '=') {
            p++;
            return ParseXpLiteral(p, end, arg);
        }
        int next = str::IndexOf(Str((char*)p, (int)(end - p)), needle);
        idx = next < 0 ? -1 : (int)(p - js.s) + next;
    }
    return false;
}

// one argument of _b._c(...): a literal, or a variable the link script set
static bool ParseXpArg(Str js, const char*& p, const char* end, XpArg& arg) {
    SkipJsWs(p, end);
    if (p >= end || !IsJsIdentStart(*p)) {
        return ParseXpLiteral(p, end, arg);
    }
    const char* start = p;
    while (p < end && IsJsIdentChar(*p)) {
        p++;
    }
    return ParseXpVar(js, Str((char*)start, (int)(p - start)), arg);
}

static void XpAppendItem(PageDestinationJsMenu* menu, Str item, int level, Str ret) {
    menu->items.Append(item);
    menu->returns.Append(ret);
    VecAppend(menu->levels, level);
}

// What _c() shows for one index array entry: t[a], or "t[a] = t[b]" for a pair
static TempStr XpEntryText(StrVec& strings, XpEntry e, bool isPair) {
    int n = len(strings);
    Str a = e.a >= 0 && e.a < n ? strings[e.a] : Str{};
    if (!isPair) {
        return str::DupTemp(a);
    }
    Str b = e.b >= 0 && e.b < n ? strings[e.b] : Str{};
    return fmt("%s = %s", a, b);
}

// A submenu: the first entry is its title, the others its items. jumps picks
// _c()'s jj_ form, where a pair is [item, page] going to named dest "[{page}]"
static void XpAppendSubmenu(PageDestinationJsMenu* menu, StrVec& strings, XpArg& arg, bool jumps) {
    for (int i = 0; i < len(arg.entries); i++) {
        XpEntry e = arg.entries[i];
        bool isPair = e.b >= 0;
        TempStr text = XpEntryText(strings, e, isPair && !jumps);
        TempStr ret = jumps && isPair && i > 0 ? fmt("[{%d}]", e.b) : TempStr{};
        XpAppendItem(menu, text, i == 0 ? 0 : 1, ret);
    }
}

// Siemens Xpedition (SCH2PDF): a link runs _b._c(symbol, prop, page, jumps)
// with index arrays into the document's string table. _c() shows nested menus:
// symbol [title, item], prop [title, items...], "Push Schematic" going to
// 0-based page `page` when it isn't '', and jumps [title, [item, dest]...].
// Named dest returns stay "[{n}]" for the engine to resolve (issue #6517).
bool ParseXpeditionMenu(Str linkJs, StrVec& strings, PageDestinationJsMenu* menu) {
    constexpr int kPushSchematicStr = 2;
    Str name = ExtractJsCallName(linkJs);
    if (!menu || len(strings) <= kPushSchematicStr || !str::Eq(name, StrL("_c"))) {
        return false;
    }
    const char* p = name.s + len(name);
    const char* end = linkJs.s + len(linkJs);
    SkipJsWs(p, end);
    if (p >= end || *p != '(') {
        return false;
    }
    p++;

    constexpr int kArgs = 4;
    XpArg args[kArgs];
    for (int i = 0; i < kArgs; i++) {
        if (!ParseXpArg(linkJs, p, end, args[i])) {
            return false;
        }
        SkipJsWs(p, end);
        char want = i == kArgs - 1 ? ')' : ',';
        if (p >= end || *p != want) {
            return false;
        }
        p++;
    }
    XpArg& symbol = args[0];
    XpArg& prop = args[1];
    XpArg& page = args[2];
    XpArg& jumps = args[3];
    if (!symbol.isArray || !prop.isArray || page.isArray || !jumps.isArray) {
        return false;
    }

    // _c() always shows the symbol submenu, from its first two entries
    if (len(symbol.entries) >= 2) {
        XpAppendItem(menu, XpEntryText(strings, symbol.entries[0], false), 0, {});
        XpAppendItem(menu, XpEntryText(strings, symbol.entries[1], false), 1, {});
    }
    XpAppendSubmenu(menu, strings, prop, false);
    if (len(page.scalar) > 0 && str::IsDigit(page.scalar.s[0])) {
        XpAppendItem(menu, strings[kPushSchematicStr], 0, fmt("#%s", page.scalar));
    }
    XpAppendSubmenu(menu, strings, jumps, true);
    return len(menu->items) > 0;
}

// What picking item i of a JavaScript menu does: launch a URL, go to a page,
// or else copy the item's text (issue #3940).
JsMenuAction GetJsMenuAction(PageDestinationJsMenu* dest, int i) {
    JsMenuAction res;
    if (!dest || i < 0 || i >= len(dest->items)) {
        return res;
    }

    Str ret = i < len(dest->returns) ? dest->returns[i] : Str{};
    if (len(ret) > 0) {
        // KiCad: "#<n>" sets the 0-based this.pageNum; file:///<net> names a net, not a file
        if (ret.s[0] == '#' && len(ret) > 1 && str::IsDigit(ret.s[1])) {
            res.pageNo = ParseInt(Str(ret.s + 1, len(ret) - 1)) + 1;
        } else if (IsExternalUrl(ret) || str::StartsWithI(ret, StrL("ftp://"))) {
            res.url = ret;
        } else {
            res.copyText = dest->items[i];
        }
        return res;
    }

    // Altium: "Datasheet: https://..."
    Str url = dest->items[i];
    int colon = str::IndexOf(url, StrL(": "));
    if (colon >= 0) {
        url = Str(url.s + colon + 2, url.len - colon - 2);
        str::TrimWs(url);
    }
    if (IsExternalUrl(url) || str::StartsWithI(url, StrL("ftp://"))) {
        res.url = url;
        return res;
    }
    res.copyText = dest->items[i];
    return res;
}

// First identifier that is followed by '(', skipping JS keywords.
Str ExtractJsCallName(Str js) {
    if (len(js) == 0) {
        return {};
    }
    const char* p = js.s;
    const char* end = js.s + len(js);
    while (p < end) {
        if (!IsJsIdentStart(*p)) {
            p++;
            continue;
        }
        const char* start = p;
        p++;
        while (p < end && IsJsIdentChar(*p)) {
            p++;
        }
        Str ident{start, (int)(p - start)};
        SkipJsWs(p, end);
        if (p < end && *p == '(' && !IsJsReservedCallName(ident)) {
            return ident;
        }
    }
    return {};
}

PageDestinationJsMenu::PageDestinationJsMenu() {
    kind = kindDestinationJsMenu;
    pageNo = -1;
}

PageDestinationJsMenu::~PageDestinationJsMenu() {
    str::Free(tooltip);
}

// Hover text: one menu line per row, skipping "-" separators.
Str PageDestinationJsMenu::GetValue() {
    if (tooltip) {
        return tooltip;
    }
    if (len(items) == 0) {
        return {};
    }
    str::Builder b;
    for (int i = 0; i < len(items); i++) {
        Str it = items[i];
        if (str::Eq(it, StrL("-"))) {
            continue;
        }
        if (len(b) > 0) {
            b.AppendChar('\n');
        }
        // submenu items indented under their title
        for (int lvl = Level(i); lvl > 0; lvl--) {
            b.Append(StrL("  "));
        }
        b.Append(it);
    }
    tooltip = b.TakeStr();
    return tooltip;
}

int PageDestinationJsMenu::Level(int i) {
    return i >= 0 && i < len(levels) ? levels[i] : 0;
}

// true when item i is the title of a submenu: the next item is deeper
bool PageDestinationJsMenu::IsSubmenu(int i) {
    return i + 1 < len(items) && Level(i + 1) > Level(i);
}

IPageDestination* NewSimpleDest(Arena* arena, int pageNo, RectF rect, float zoom, Str value) {
    if (value) {
        return arena ? New<PageDestinationURL>(arena, value) : new PageDestinationURL(value);
    }
    auto* res = arena ? New<PageDestination>(arena) : new PageDestination();
    res->pageNo = pageNo;
    res->rect = rect;
    res->kind = kindDestinationScrollTo;
    res->zoom = zoom;
    return res;
}

IPageDestination* NewSimpleDest(int pageNo, RectF rect, float zoom, Str value) {
    return NewSimpleDest(nullptr, pageNo, rect, zoom, value);
}

bool IPageElement::Is(Kind expectedKind) {
    return kind == expectedKind;
}

// Sanitize a string for display in a single-line tree-view control (e.g. a
// bookmark/TOC label): drop soft hyphens and turn control chars / line
// separators into spaces, so they don't render as a stray hyphen or as
// boxes (#2647).
static TempStr CleanupTreeViewControlStringTemp(Str s) {
    if (len(s) == 0) {
        return {};
    }
    TempWStr ws = ToWStrTemp(s);
    // soft hyphen (U+00AD): an invisible line-break hint, but rendered as a
    // visible hyphen by some fonts
    ws.len -= wstr::RemoveCharsInPlace(ws, L"\x00ad");
    // control chars (incl. embedded newlines/tabs) and the Unicode line and
    // paragraph separators render as boxes in a single-line label
    for (int i = 0; i < ws.len; i++) {
        wchar_t c = ws.s[i];
        if (c < 0x20 || c == 0x7f || c == 0x2028 || c == 0x2029) {
            ws.s[i] = L' ';
        }
    }
    // collapse the runs of whitespace we just introduced (and trim)
    ws.len -= wstr::NormalizeWSInPlace(ws);
    return ToUtf8Temp(ws);
}

TocItem* AllocTocItem(Arena* arena, Str title, int pageNo) {
    auto* item = (TocItem*)AllocZero(arena, sizeof(TocItem));
    item->title = str::Dup(arena, CleanupTreeViewControlStringTemp(title));
    item->pageNo = pageNo;
    item->color = kColorUnset;
    return item;
}

static AtomicInt gTocItemsFreed = 0;

// changes whenever ToC items are freed, so a cache keyed on TocItem pointers
// can't mistake a new item at a freed one's address for it
int TocItemsFreedGeneration() {
    return AtomicIntGet(&gTocItemsFreed);
}

void FreeTocItemRec(Arena* arena, TocItem* item) {
    if (!item) {
        return;
    }
    AtomicIntInc(&gTocItemsFreed);
    FreeTocItemRec(arena, item->child);
    // arena dests: destructor only; heap dests: delete
    if (!item->destNotOwned && item->dest) {
        if (arena) {
            item->dest->~IPageDestination();
        } else {
            delete item->dest;
        }
        item->dest = nullptr;
    }
    FreeTocItemRec(arena, item->next);
    Free(arena, item->title.s);
    Free(arena, item);
}

void TocItem::AddSiblingAtEnd(TocItem* sibling) {
    TocItem* item = this;
    while (item->next) {
        item = item->next;
    }
    item->next = sibling;
    sibling->parent = item->parent;
}

int TocItem::ChildCount() {
    return ListLen(child);
}

TocItem* TocItem::ChildAt(int n) {
    if (n == 0) {
        currChild = child;
        currChildNo = 0;
        return child;
    }
    // speed up sequential iteration over children
    if (currChild != nullptr && n == currChildNo + 1) {
        currChild = currChild->next;
        ++currChildNo;
        return currChild;
    }
    auto* node = child;
    while (n > 0 && node) {
        n--;
        node = node->next;
    }
    return node;
}

bool TocItem::IsExpanded() {
    return child && (isOpenDefault != isOpenToggled);
}

bool TocItem::PageNumbersMatch() const {
    int destPageNo = PageDestGetPageNo(dest);
    if (destPageNo <= 0) {
        return true; // TODO: should be false?
    }
    if (pageNo != destPageNo) {
        logf("pageNo: %d, dest->pageNo: %d\n", pageNo, destPageNo);
        return false;
    }
    return true;
}

TocTree* AllocTocTree(Arena* arena, TocItem* root) {
    return New<TocTree>(arena, root, arena);
}

void DestroyTocTree(TocTree* tree) {
    if (tree) {
        tree->~TocTree();
    }
}

TocTree::TocTree(TocItem* root, Arena* arena) : root(root), arena(arena) {}

// arena items are not heap-freed; dests still run their destructor
TocTree::~TocTree() {
    FreeTocItemRec(arena, root);
    root = nullptr;
}

// TreeModel
TreeItem TocTree::Root() {
    return (TreeItem)root;
}

Str TocTree::Text(TreeItem ti) {
    auto* tocItem = (TocItem*)ti;
    return tocItem->title;
}

TreeItem TocTree::Parent(TreeItem ti) {
    auto* tocItem = (TocItem*)ti;
    return (TreeItem)tocItem->parent;
}

int TocTree::ChildCount(TreeItem ti) {
    auto* tocItem = (TocItem*)ti;
    return tocItem->ChildCount();
}

TreeItem TocTree::ChildAt(TreeItem ti, int idx) {
    auto* tocItem = (TocItem*)ti;
    return (TreeItem)tocItem->ChildAt(idx);
}

bool TocTree::IsExpanded(TreeItem ti) {
    auto* tocItem = (TocItem*)ti;
    return tocItem->IsExpanded();
}

void TocTree::SetUserData(TreeItem ti, uintptr_t userData) {
    TocItem* tocItem = (TocItem*)ti;
    tocItem->userData = userData;
}

uintptr_t TocTree::GetUserData(TreeItem ti) {
    TocItem* tocItem = (TocItem*)ti;
    return tocItem->userData;
}

void EnsureFullLayout(EngineBase* engine) {
    if (!engine) {
        return;
    }
    engine->EnsureAllChaptersLaidOut();
}

RenderPageArgs::RenderPageArgs(int pageNo, float zoom, int rotation, RectF* pageRect, RenderTarget target,
                               AbortCookie** cookie_out)
    : pageNo(pageNo), zoom(zoom), rotation(rotation), pageRect(pageRect), target(target), cookie_out(cookie_out) {}

enum class TextExtractionState {
    NotExtracted,
    Pending,
    Finished,
};

struct TextCacheEntry {
    PageText data;
    PageText ocrSource; // points into retired text while OCR is cached
    TextExtractionState state = TextExtractionState::NotExtracted;
    bool recognized = false;

    // Consume text; a concurrent extraction may have filled this slot.
    void StoreText(PageText text) {
        if (state == TextExtractionState::Finished) {
            FreePageText(&text);
            return;
        }
        FreePageText(&data);
        data = text;
        state = TextExtractionState::Finished;
    }
};

// Cache each chapter separately so later layout cannot shift cached pages.
struct ChapterTextCache {
    Vec<TextCacheEntry> pages;

    ~ChapterTextCache() {
        for (TextCacheEntry& page : pages) {
            FreePageText(&page.data);
        }
    }
};

struct PageTextCache {
    u64 revision = 0;
    int recognizedPages = 0;
    Vec<ChapterTextCache*> chapters; // index = chapter - 1; entries lazily created
    // invalidated text: callers may still hold its pointers, so it lives as long as the engine
    Vec<PageText> retired;

    ~PageTextCache() {
        DeleteVecMembers(chapters);
        for (PageText& pt : retired) {
            FreePageText(&pt);
        }
    }

    // Existing page entry, without creating or growing its chapter cache.
    TextCacheEntry* Peek(Location loc) {
        if (!loc.IsValid() || loc.chapter > len(chapters)) {
            return nullptr;
        }
        ChapterTextCache* ct = chapters[loc.chapter - 1];
        return ct && loc.page <= len(ct->pages) ? &ct->pages[loc.page - 1] : nullptr;
    }

    // Create or grow the chapter cache, then return the requested page entry.
    TextCacheEntry* Ensure(Location loc, int count) {
        if (!loc.IsValid()) {
            return nullptr;
        }
        if (loc.chapter > len(chapters)) {
            VecResize(chapters, loc.chapter);
        }
        ChapterTextCache*& ct = chapters[loc.chapter - 1];
        if (!ct) {
            ct = new ChapterTextCache();
        }
        count = count < 1 ? 1 : count;
        if (len(ct->pages) < count) {
            VecResize(ct->pages, count);
        }
        return Peek(loc);
    }
};

int EngineBase::AddRef() {
    return AtomicRefCountAdd(&refCount);
}

// return true if deleted the object
bool EngineBase::Release() {
    int rc = AtomicRefCountDec(&refCount);
    if (rc == 0) {
        delete this;
        return true;
    }
    return false;
}

EngineBase::EngineBase() {
    static AtomicInt nextId = 0;
    instanceId = AtomicIntInc(&nextId);
    arena = ArenaNew();
    pageTextCache = new PageTextCache();
}

// Initialize plain engines lazily and keep their page counts in sync.
void EngineBase::EnsureChapterTable() {
    if (chapters.ChapterCount() == 0) {
        chapters.Init(1);
        chapters.SetPageCount(1, pageCount < 1 ? 1 : pageCount);
        return;
    }
    if (!HasChapters() && pageCount >= 1 && chapters.PageCount(1) != pageCount) {
        chapters.SetPageCount(1, pageCount);
    }
}

// background chapter layout must not resync the view after every chapter: a
// long book would relayout hundreds of times. the thread bumps this and the
// one SetPageCountFromChapters() after the loop notifies
static thread_local int gChapterLayoutQuiet = 0;

struct ChapterLayoutQuiet {
    ChapterLayoutQuiet() { gChapterLayoutQuiet++; }
    ~ChapterLayoutQuiet() { gChapterLayoutQuiet--; }
};

// keeps the flat pageCount total in sync with the chapter table and notifies
// onLayoutChanged (if set) when the generation actually moved, so a
// DisplayModel resyncs even when the layout happened on a render thread
void EngineBase::SetPageCountFromChapters() {
    pageCount = chapters.TotalPages();
    if (gChapterLayoutQuiet > 0) {
        return;
    }
    int gen = chapters.Generation();
    if (gen == notifiedGeneration) {
        return;
    }
    notifiedGeneration = gen;
    onLayoutChanged.Call();
}

int EngineBase::ChapterCount() {
    EnsureChapterTable();
    return chapters.ChapterCount();
}

bool EngineBase::HasChapters() {
    return chapters.ChapterCount() > 1;
}

int EngineBase::ChapterPageCount(int chapter) {
    EnsureChapterTable();
    if (chapter < 1 || chapter > chapters.ChapterCount()) {
        ReportIf(true);
        return 0;
    }
    if (!chapters.IsLaidOut(chapter)) {
        LayOutChapter(chapter);
        SetPageCountFromChapters();
    }
    return chapters.PageCount(chapter);
}

bool EngineBase::IsChapterLaidOut(int chapter) {
    EnsureChapterTable();
    return chapters.IsLaidOut(chapter);
}

Location EngineBase::LocationFromPageNo(int pageNo) {
    EnsureChapterTable();
    return chapters.LocationFromPageNo(pageNo);
}

int EngineBase::PageNoFromLocation(Location loc) {
    EnsureChapterTable();
    if (loc.chapter >= 1 && loc.chapter <= chapters.ChapterCount()) {
        ChapterPageCount(loc.chapter); // lay out loc.chapter first
    }
    return chapters.PageNoFromLocation(loc);
}

// next page, crossing into the following chapter at a chapter's last page;
// unchanged at the last page of the last chapter
Location EngineBase::NextLocation(Location loc) {
    loc = ClampLocation(loc);
    int n = ChapterPageCount(loc.chapter);
    if (loc.page < n) {
        return {loc.chapter, loc.page + 1};
    }
    if (loc.chapter < ChapterCount()) {
        return {loc.chapter + 1, 1};
    }
    return loc;
}

// previous page, crossing into the prior chapter's last page (laying it out
// if needed); unchanged at page 1 of chapter 1
Location EngineBase::PrevLocation(Location loc) {
    loc = ClampLocation(loc);
    if (loc.page > 1) {
        return {loc.chapter, loc.page - 1};
    }
    if (loc.chapter > 1) {
        int n = ChapterPageCount(loc.chapter - 1);
        return {loc.chapter - 1, n};
    }
    return loc;
}

Location EngineBase::LastLocation() {
    int c = ChapterCount();
    int n = ChapterPageCount(c);
    return {c, n};
}

Location EngineBase::ClampLocation(Location loc) {
    int c = limitValue(loc.chapter, 1, ChapterCount());
    int n = ChapterPageCount(c);
    int p = limitValue(loc.page, 1, n);
    return {c, p};
}

int EngineBase::LayoutGeneration() {
    EnsureChapterTable();
    return chapters.Generation();
}

// print / dump / full-document search / PDF export / stress test: today's open
// cost, paid only when the caller actually needs every chapter laid out
void EngineBase::EnsureAllChaptersLaidOut() {
    int n = ChapterCount();
    for (int c = 1; c <= n; c++) {
        ChapterPageCount(c);
    }
}

int EngineBase::ChaptersLaidOut() {
    int n = ChapterCount();
    int laid = 0;
    for (int c = 1; c <= n; c++) {
        if (IsChapterLaidOut(c)) {
            laid++;
        }
    }
    return laid;
}

struct ChapterLayoutJob {
    EngineBase* engine = nullptr;
    int job = 0;
};

// test hook: holds background layout so a test can act on placeholder chapters
static AtomicInt gChapterLayoutHold = 0;

void SetChapterLayoutHold(bool hold) {
    AtomicIntSet(&gChapterLayoutHold, hold ? 1 : 0);
}

bool EngineBase::LayoutJobCurrent(int id) {
    return AtomicIntGet(&layoutJob) == id;
}

void EngineBase::FlushPageCount() {
    SetPageCountFromChapters();
}

void EngineBase::ReportLayoutProgress(int done, int total, bool finished) {
    if (!onChapterLayoutProgress.IsValid()) {
        return;
    }
    ChapterLayoutProgress prog;
    prog.done = done;
    prog.total = total;
    prog.finished = finished;
    onChapterLayoutProgress.Call(&prog);
}

// one chapter at a time, then a single page-count notification. stops when a
// newer job starts (the document closed, or a restyle reset the chapters)
static void ChapterLayoutThread(ChapterLayoutJob* job) {
    EngineBase* engine = job->engine;
    int id = job->job;
    delete job;
    AutoRelease release(engine);
    // shutdown waits for this thread: laying out uses fonts it frees
    defer {
        AtomicIntDec(&gDangerousThreadCount);
    };

    int total = engine->ChapterCount();
    {
        ChapterLayoutQuiet quiet;
        for (int c = 1; c <= total; c++) {
            while (AtomicIntGet(&gChapterLayoutHold) && engine->LayoutJobCurrent(id)) {
                SleepInMs(10);
            }
            if (!engine->LayoutJobCurrent(id)) {
                return;
            }
            if (!engine->IsChapterLaidOut(c)) {
                // count only. publishing here shifts flat page numbers under
                // whatever the UI thread is doing with them (GoToPage, render)
                engine->WarmChapter(c);
            }
            if (!engine->LayoutJobCurrent(id)) {
                return;
            }
            engine->ReportLayoutProgress(c, total, false);
        }
    }
    if (engine->LayoutJobCurrent(id)) {
        // the UI thread publishes the counts (LayOutChapter is cheap once
        // WarmChapter has paginated) and then resyncs the page total
        engine->ReportLayoutProgress(total, total, true);
    }
}

// the open path lays out the chapter being read first; this counts the rest
// so the flat page total can update without blocking open
void EngineBase::StartBackgroundChapterLayout() {
    if (!HasChapters()) {
        return;
    }
    int total = ChapterCount();
    if (ChaptersLaidOut() >= total) {
        return;
    }
    int id = AtomicIntInc(&layoutJob);
    AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto* job = new ChapterLayoutJob();
    job->engine = this;
    job->job = id;
    RunAsync(MkFunc0(ChapterLayoutThread, job), StrL("ChapterLayout"));
}

void EngineBase::CancelBackgroundChapterLayout() {
    AtomicIntInc(&layoutJob);
}

// default: do the full layout. MuPDF overrides this with a count that does
// not publish, so a background thread can't shift flat page numbers
void EngineBase::WarmChapter(int chapter) {
    LayOutChapter(chapter);
}

void EngineBase::PublishWarmedChapters() {
    {
        ChapterLayoutQuiet quiet;
        EnsureAllChaptersLaidOut();
    }
    FlushPageCount();
}

// default: single-chapter (or already laid-out) engines have nothing to do
int EngineBase::LayOutChapter(int chapter) {
    int n = chapters.PageCount(chapter);
    chapters.SetPageCount(chapter, n);
    return n;
}

TempStr EngineBase::MakeBookmarkTemp(Location loc) {
    int n = ChapterPageCount(loc.chapter);
    return fmt("%d:%d:%d", loc.chapter, loc.page, n);
}

// "chapter:page:pagesInChapterWhenSaved"; scales page proportionally when the
// chapter's page count changed since the bookmark was made (re-pagination)
Location EngineBase::LookupBookmark(Str s) {
    int chapter = 0;
    int page = 0;
    int savedCount = 0;
    Str end = str::Parse(s, "%d:%d:%d%$", &chapter, &page, &savedCount);
    if (str::IsNull(end) || chapter < 1 || page < 1 || savedCount < 1) {
        return kInvalidLocation;
    }
    // the document may have changed since the bookmark was made and lost chapters
    int cnt = ChapterCount();
    chapter = chapter > cnt ? cnt : chapter;
    int newCount = ChapterPageCount(chapter);
    if (newCount >= 1 && savedCount != newCount) {
        page = (int)roundf((float)page * (float)newCount / (float)savedCount);
        page = page < 1 ? 1 : page;
    }
    return ClampLocation({chapter, page});
}

Location EngineBase::ResolveDest(IPageDestination* dest) {
    if (!dest) {
        return kInvalidLocation;
    }
    if (dest->loc.IsValid()) {
        return dest->loc;
    }
    if (dest->pageNo >= 1) {
        dest->loc = LocationFromPageNo(dest->pageNo);
        return dest->loc;
    }
    return kInvalidLocation;
}

// document errors (mupdf warnings/errors may arrive from render threads)
void EngineBase::AppendError(Str msg) {
    ScopedMutex scope(&errorsLock);
    errors.Append(msg);
}

bool EngineBase::HasErrors() {
    ScopedMutex scope(&errorsLock);
    return len(errors) > 0;
}

// copied under the lock: render threads may append (and reallocate) meanwhile
TempStr EngineBase::GetErrorsTextTemp() {
    ScopedMutex scope(&errorsLock);
    return str::DupTemp(ToStr(errors));
}

Func1<EngineBase*> gOnEngineDestroyed;

EngineBase::~EngineBase() {
    gOnEngineDestroyed.Call(this);
    delete pageTextCache;
    str::Free(defaultExt);
    LogArenaStats(StrL("engine"), arena);
    ArenaDelete(arena);
}

struct TextExtractionThreadData {
    EngineBase* engine = nullptr;
    int pageNo = 0;
};

static void ExtractTextThread(TextExtractionThreadData* data) {
    data->engine->GetTextForPage(data->pageNo);
    data->engine->ReleaseTextExtractionThreadContext();
    data->engine->Release();
    delete data;
    AtomicIntDec(&gDangerousThreadCount);
}

Location EngineBase::TextLocation(int pageNo) {
    ReportIf(pageNo < 1 || pageNo > pageCount);
    if (pageNo < 1 || pageNo > pageCount) {
        return kInvalidLocation;
    }
    return LocationFromPageNo(pageNo);
}

// cached per-page text. First call on a page extracts text and caches it,
// subsequent calls return the cached copy. The returned pointers are owned
// by EngineBase and remain valid for the lifetime of the engine.
bool EngineBase::HasTextForPage(int pageNo) {
    Location loc = TextLocation(pageNo);
    if (!loc.IsValid()) {
        return false;
    }
    ScopedMutex scope(&textCacheLock);
    TextCacheEntry* page = pageTextCache->Peek(loc);
    return page && (bool)page->data.text;
}

bool EngineBase::CanSelectPageText() {
    if (!isImageCollection) {
        return true;
    }
    ScopedMutex scope(&textCacheLock);
    return pageTextCache->recognizedPages > 0;
}

void EngineBase::RequestTextExtraction(int pageNo) {
    Location loc = TextLocation(pageNo);
    if (!loc.IsValid()) {
        return;
    }
    int count = ChapterPageCount(loc.chapter);

    {
        ScopedMutex scope(&textCacheLock);
        TextCacheEntry* page = pageTextCache->Ensure(loc, count);
        if (!page || page->data.text || page->state != TextExtractionState::NotExtracted) {
            return;
        }
        page->state = TextExtractionState::Pending;
    }

    AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto* data = new TextExtractionThreadData();
    data->engine = this;
    data->pageNo = pageNo;
    auto fn = MkFunc0<TextExtractionThreadData>(ExtractTextThread, data);
    ThreadHandle thread = StartThread(fn, StrL("ExtractPageText"));
    if (thread) {
        SafeCloseThreadHandle(&thread);
        return;
    }

    {
        ScopedMutex scope(&textCacheLock);
        TextCacheEntry* page = pageTextCache->Ensure(loc, count);
        if (page && len(page->data.text) == 0) {
            page->state = TextExtractionState::NotExtracted;
        }
    }
    AtomicIntDec(&gDangerousThreadCount);
    Release();
    delete data;
}

// default always succeeds; EngineMupdf fails when locks are contended
bool EngineBase::TryExtractPageText(int pageNo, PageText* out) {
    *out = ExtractPageText(pageNo);
    return true;
}

// like GetElements but returns false (and no elements) if the engine can't
// acquire locks without blocking. Default always succeeds; EngineMupdf fails
// when a render thread holds them
bool EngineBase::TryGetElements(int pageNo, Vec<IPageElement*>* out) {
    *out = GetElements(pageNo);
    return true;
}

static Str ReturnPageText(const PageText& pt, int* lenOut, Rect** coordsOut, QuadF** quadsOut) {
    if (lenOut) {
        *lenOut = pt.nCodepoints;
    }
    if (coordsOut) {
        *coordsOut = pt.coords;
    }
    if (quadsOut) {
        *quadsOut = pt.quads;
    }
    // str::Builder-backed buffers reserve a NUL slot at .len
    if (pt.text.s && len(pt.text) >= 0 && pt.text.s[len(pt.text)] != 0) {
        pt.text.s[len(pt.text)] = 0;
    }
    return pt.text;
}

bool EngineBase::ReadPageText(int pageNo, TextReadMode mode, Str& text, int* lenOut, Rect** coordsOut,
                              QuadF** quadsOut) {
    Location loc = TextLocation(pageNo);
    if (!loc.IsValid()) {
        text = ReturnPageText({}, lenOut, coordsOut, quadsOut);
        return true;
    }
    int count = ChapterPageCount(loc.chapter);

    bool extract;
    {
        ScopedMutex scope(&textCacheLock);
        TextCacheEntry* page = pageTextCache->Ensure(loc, count);
        // Finished includes textless pages. Pending still allows synchronous extraction.
        extract = page->state != TextExtractionState::Finished;
        if (extract && mode == TextReadMode::Blocking) {
            page->state = TextExtractionState::Pending;
        }
    }

    if (extract) {
        PageText extracted;
        if (mode == TextReadMode::Blocking) {
            extracted = ExtractPageText(pageNo);
        } else if (!TryExtractPageText(pageNo, &extracted)) {
            text = ReturnPageText({}, lenOut, coordsOut, quadsOut);
            return false;
        }
        EnsurePageText(&extracted);

        ScopedMutex scope(&textCacheLock);
        pageTextCache->Ensure(loc, count)->StoreText(extracted);
    }

    ScopedMutex scope(&textCacheLock);
    TextCacheEntry* page = pageTextCache->Ensure(loc, count);
    text = ReturnPageText(page->data, lenOut, coordsOut, quadsOut);
    return true;
}

// Returns false with empty outputs when extraction would block.
bool EngineBase::TryGetTextForPage(int pageNo, int* lenOut, Rect** coordsOut, QuadF** quadsOut) {
    Str text;
    return ReadPageText(pageNo, TextReadMode::Nonblocking, text, lenOut, coordsOut, quadsOut);
}

Str EngineBase::GetTextForPage(int pageNo, int* lenOut, Rect** coordsOut, QuadF** quadsOut) {
    Str text;
    ReadPageText(pageNo, TextReadMode::Blocking, text, lenOut, coordsOut, quadsOut);
    return text;
}

u64 EngineBase::TextCacheRevision() {
    ScopedMutex scope(&textCacheLock);
    return pageTextCache->revision;
}

bool EngineBase::HasOcrText(int pageNo) {
    Location loc = TextLocation(pageNo);
    ScopedMutex scope(&textCacheLock);
    auto* entry = pageTextCache->Peek(loc);
    return entry && entry->recognized;
}

PageText EngineBase::OcrSourceText(int pageNo) {
    GetTextForPage(pageNo);
    Location loc = TextLocation(pageNo);
    ScopedMutex scope(&textCacheLock);
    const auto* entry = pageTextCache->Peek(loc);
    return entry ? (entry->recognized ? entry->ocrSource : entry->data) : PageText{};
}

// Store the combined text only while it still corresponds to the original page.
bool EngineBase::CacheOcrPageText(int pageNo, u64 revision, const PageText& source, PageText* text, OcrPageMode mode) {
    Location loc = TextLocation(pageNo);
    if (!loc.IsValid() || !text->nCodepoints) {
        return false;
    }
    int count = ChapterPageCount(loc.chapter);
    ScopedMutex scope(&textCacheLock);
    if (revision != pageTextCache->revision) {
        return false;
    }
    auto* entry = pageTextCache->Ensure(loc, count);
    if (entry->recognized && mode != OcrPageMode::Redo) {
        return false;
    }
    const auto& original = entry->recognized ? entry->ocrSource : entry->data;
    if (source.text.s != original.text.s || source.coords != original.coords) {
        return false;
    }
    if (entry->data.text.s || entry->data.coords || entry->data.quads) {
        VecAppend(pageTextCache->retired, entry->data);
    }
    if (!entry->recognized) {
        entry->ocrSource = entry->data;
        entry->recognized = true;
        pageTextCache->recognizedPages++;
    }
    entry->data = *text;
    entry->state = TextExtractionState::Finished;
    *text = {};
    return true;
}

void EngineBase::InvalidateTextForPage(int pageNo) {
    if (pageNo < 1 || pageNo > pageCount) {
        return;
    }
    Location loc = LocationFromPageNo(pageNo);
    if (!loc.IsValid()) {
        return;
    }
    ScopedMutex scope(&textCacheLock);
    pageTextCache->revision++;
    TextCacheEntry* page = pageTextCache->Peek(loc);
    if (!page) {
        return;
    }
    if (page->data.text || page->data.coords || page->data.quads) {
        VecAppend(pageTextCache->retired, page->data);
    }
    pageTextCache->recognizedPages -= page->recognized ? 1 : 0;
    *page = {};
}

// number of pages the loaded document contains. Comes from the chapter table
// (same source as LayoutGeneration()), so a caller that reads count then
// generation never sees them disagree about a concurrent chapter layout.
int EngineBase::PageCount() {
    EnsureChapterTable();
    return chapters.TotalPages();
}

// the box inside PageMediabox that actually contains any relevant content
// (used for auto-cropping in Fit Content mode, can be PageMediabox)
RectF EngineBase::PageContentBox(int pageNo, RenderTarget /*target*/) {
    return PageMediabox(pageNo);
}

RectF EngineBase::PageContentBoxWithin(int pageNo, RectF region) {
    return PageContentBox(pageNo).Intersect(region);
}

const char* PdfPageBoxName(PdfPageBoxKind kind) {
    // Names follow PdfPageBoxKind order.
    static constexpr const char* names[] = {"media", "crop", "bleed", "trim", "art"};
    int idx = (int)kind;
    return idx < dimofi(names) ? names[idx] : "";
}

// Non-PDF engines have no page boxes.
void EngineBase::GetPdfPageBoxes(int /*pageNo*/, Vec<PdfPageBox>& out) {
    VecReset(out);
}

// TODO: needs a more general interface
// whether it is allowed to print the current document
bool EngineBase::AllowsPrinting() const {
    return allowsPrinting;
}

// named dest; engine-owned, do not delete
IPageDestination* EngineBase::GetNamedDest(Str /*name*/) {
    return nullptr;
}

// checks whether this document has an associated Table of Contents
bool EngineBase::HasToc() {
    TocTree* tree = GetToc();
    return tree != nullptr;
}

// returns the root element for the loaded document's Table of Contents
// caller must delete the result (when no longer needed)
TocTree* EngineBase::GetToc() {
    return nullptr;
}

// Append nonempty properties in standard order, preserving existing values.
void EngineBase::GetProperties(Props& propsOut) {
    for (DocProp prop : kCommonDocProps) {
        // font list is loaded asynchronously in ShowProperties()
        if (prop == DocProp::FontList) {
            continue;
        }
        TempStr val = GetPropertyTemp(prop);
        if (len(val) == 0) continue;
        AddProp(propsOut, prop, val);
    }
}

int EngineBase::LogicalPageCount() {
    if (logicalPageCount > 0) {
        return logicalPageCount;
    }
    return PageCount();
}

// returns a label to be displayed instead of the page number
// caller must free() the result
TempStr EngineBase::GetPageLabelTemp(int pageNo) const {
    return fmt("%d", pageNo);
}

// reverts GetPageLabel by returning the first page number having the given label
int EngineBase::GetPageByLabel(Str label) const {
    return ParseInt(label);
}

// the name of the file this engine handles
Str EngineBase::FilePath() const {
    return fileNameBase;
}

RenderedBitmap* EngineBase::GetImageForPageElement(IPageElement* /*ipel*/) {
    CrashMe();
    return nullptr;
}

// Encoded file bytes of a page-element image, when the engine still has them
// (a JPEG stream in a PDF, a page of a CBZ, …). Empty if the image only
// exists as decoded pixels. Caller must str::Free.
Str EngineBase::GetImageDataForPageElement(IPageElement*) {
    return {};
}

// A page-element image as PNG bytes, for the clipboard where it takes PNG
// (ng off Windows). Here: the encoded bytes when they already are a PNG.
// Caller must str::Free.
Str EngineBase::GetImagePngForPageElement(IPageElement* ipel) {
    Str data = GetImageDataForPageElement(ipel);
    if (len(data) > 8 && memcmp(data.s, "\x89PNG\r\n\x1a\n", 8) == 0) {
        return data;
    }
    str::Free(data);
    return {};
}

// protected:
void EngineBase::SetFilePath(Str s) {
    fileNameBase = s ? str::Dup(arena, s) : Str();
}

// applies zoom and rotation to a point in user/page space converting
// it into device/screen space - or in the inverse direction
PointF EngineBase::Transform(PointF pt, int pageNo, float zoom, int rotation, bool inverse) {
    RectF rc = RectF(pt, SizeF());
    RectF rect = Transform(rc, pageNo, zoom, rotation, inverse);
    return rect.TL();
}

RectF EngineBase::Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse) {
    TransformDir dir = inverse ? TransformDir::ToPage : TransformDir::ToScreen;
    SizeF page = zoom > 0 ? PageMediabox(pageNo).Size() : SizeF{};
    PointF tl = TransformPagePoint(rect.TL(), page, zoom, rotation, dir);
    PointF br = TransformPagePoint(rect.BR(), page, zoom, rotation, dir);
    return RectF::FromXY(tl, br);
}

PointF TransformPagePoint(PointF pt, SizeF page, float zoom, int rotation, TransformDir dir) {
    ReportIf(zoom <= 0);
    if (zoom <= 0) {
        return pt;
    }
    if (dir == TransformDir::ToPage) {
        page.dx *= zoom;
        page.dy *= zoom;
        if (rotation % 180 != 0) {
            std::swap(page.dx, page.dy);
        }
        rotation = -rotation;
        zoom = 1.0f / zoom;
    }

    rotation = NormalizeRotation(rotation);
    PointF res = pt;
    if (rotation == 90) {
        res = PointF(page.dy - pt.y, pt.x);
    } else if (rotation == 180) {
        res = PointF(page.dx - pt.x, page.dy - pt.y);
    } else if (rotation == 270) {
        res = PointF(pt.y, page.dx - pt.x);
    }
    res.x *= zoom;
    res.y *= zoom;
    return res;
}

EnginePdfProxy::~EnginePdfProxy() {
    if (pdfEngine) {
        pdfEngine->Release();
    }
}

RectF EnginePdfProxy::PageMediabox(int pageNo) {
    return pdfEngine->PageMediabox(pageNo);
}

RectF EnginePdfProxy::PageContentBox(int pageNo, RenderTarget target) {
    return pdfEngine->PageContentBox(pageNo, target);
}

RectF EnginePdfProxy::PageContentBoxWithin(int pageNo, RectF region) {
    return pdfEngine->PageContentBoxWithin(pageNo, region);
}

Pixmap* EnginePdfProxy::RenderPage(RenderPageArgs& args) {
    return pdfEngine->RenderPage(args);
}

RectF EnginePdfProxy::Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse) {
    return pdfEngine->Transform(rect, pageNo, zoom, rotation, inverse);
}

Str EnginePdfProxy::GetFileData() {
    return file::ReadFile(FilePath());
}

PageText EnginePdfProxy::ExtractPageText(int pageNo) {
    return pdfEngine->ExtractPageText(pageNo);
}

bool EnginePdfProxy::HasClipOptimizations(int pageNo) {
    return pdfEngine->HasClipOptimizations(pageNo);
}

TempStr EnginePdfProxy::GetPropertyTemp(DocProp prop) {
    if (!pdfEngine) {
        return {};
    }
    static const DocProp omitted[] = {DocProp::CreationDate, DocProp::ModificationDate, DocProp::PdfVersion,
                                      DocProp::PdfProducer, DocProp::PdfFileStructure};
    for (DocProp candidate : omitted) {
        if (candidate == prop) {
            return {};
        }
    }
    return pdfEngine->GetPropertyTemp(prop);
}

bool EnginePdfProxy::BenchLoadPage(int pageNo) {
    return pdfEngine->BenchLoadPage(pageNo);
}

Vec<IPageElement*> EnginePdfProxy::GetElements(int pageNo) {
    return pdfEngine->GetElements(pageNo);
}

RenderedBitmap* EnginePdfProxy::GetImageForPageElement(IPageElement* ipel) {
    return pdfEngine->GetImageForPageElement(ipel);
}

Str EnginePdfProxy::GetImageDataForPageElement(IPageElement* ipel) {
    return pdfEngine->GetImageDataForPageElement(ipel);
}

Str EnginePdfProxy::GetImagePngForPageElement(IPageElement* ipel) {
    return pdfEngine->GetImagePngForPageElement(ipel);
}

bool EnginePdfProxy::TryGetElements(int pageNo, Vec<IPageElement*>* out) {
    return pdfEngine->TryGetElements(pageNo, out);
}

bool EnginePdfProxy::TryExtractPageText(int pageNo, PageText* out) {
    return pdfEngine->TryExtractPageText(pageNo, out);
}

void EnginePdfProxy::ReleaseTextExtractionThreadContext() {
    pdfEngine->ReleaseTextExtractionThreadContext();
}

void EnginePdfProxy::GetPdfPageBoxes(int pageNo, Vec<PdfPageBox>& out) {
    pdfEngine->GetPdfPageBoxes(pageNo, out);
}

int EnginePdfProxy::GetOpenActionPageNo() {
    return pdfEngine->GetOpenActionPageNo();
}

Location EnginePdfProxy::ResolveDest(IPageDestination* dest) {
    return pdfEngine->ResolveDest(dest);
}

TempStr EnginePdfProxy::GetPageLabelTemp(int pageNo) const {
    return pdfEngine->GetPageLabelTemp(pageNo);
}

int EnginePdfProxy::GetPageByLabel(Str label) const {
    return pdfEngine->GetPageByLabel(label);
}

void EnginePdfProxy::GetBitmapRecolorSkipRects(int pageNo, float zoom, int rotation, const RectF& renderPageRect,
                                               Size bmpSize, Vec<Rect>& skipRects) {
    pdfEngine->GetBitmapRecolorSkipRects(pageNo, zoom, rotation, renderPageRect, bmpSize, skipRects);
}

IPageElement* EnginePdfProxy::GetElementAtPos(int pageNo, PointF pt) {
    return pdfEngine->GetElementAtPos(pageNo, pt);
}

bool EnginePdfProxy::HandleLink(IPageDestination* dest, ILinkHandler* lh) {
    return pdfEngine->HandleLink(dest, lh);
}

IPageDestination* EnginePdfProxy::GetNamedDest(Str name) {
    return pdfEngine->GetNamedDest(name);
}

TocTree* EnginePdfProxy::GetToc() {
    return pdfEngine->GetToc();
}

void EnginePdfProxy::CopyStateFromPdfEngine() {
    preferredLayout = pdfEngine->preferredLayout;
    fileDPI = pdfEngine->fileDPI;
    allowsPrinting = pdfEngine->AllowsPrinting();
    allowsCopyingText = pdfEngine->allowsCopyingText;
    decryptionKey = str::Dup(arena, pdfEngine->decryptionKey);
    pageCount = pdfEngine->PageCount();
    hasPageLabels = pdfEngine->hasPageLabels;
    logicalPageCount = pdfEngine->LogicalPageCount();
}

// an engine that follows a link itself (mupdf, djvu, ebook) overrides this;
// false lets the caller's link handler follow it
bool EngineBase::HandleLink(IPageDestination* /*dest*/, ILinkHandler* /*linkHandler*/) {
    return false;
}

bool SaveFileOrData(Str srcFilePath, Str data, Str dstFilePath) {
    if (srcFilePath && file::Copy(dstFilePath, srcFilePath, false)) {
        return true;
    }
    return len(data) != 0 && file::WriteFile(dstFilePath, data);
}
