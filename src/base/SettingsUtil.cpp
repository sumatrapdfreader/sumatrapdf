/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/SquareTreeParser.h"
#include "base/SettingsUtil.h"

static inline const StructInfo* GetSubstruct(const FieldInfo& field) {
    return (const StructInfo*)field.value;
}

static Str FieldDefaultStr(const FieldInfo& field) {
    return Str((const char*)field.value);
}

// an enum setting keeps a listed value (any case) and empty when allowed;
// anything else falls back to the default
static Str ValidEnumValue(const FieldInfo& field, Str value) {
    if (!field.enumValues) {
        return value;
    }
    if (len(value) == 0) {
        return field.enumEmpty ? value : FieldDefaultStr(field);
    }
    for (const char** v = field.enumValues; *v; v++) {
        if (str::EqI(value, Str(*v))) {
            return value;
        }
    }
    logf("ValidEnumValue: '%s' is not a valid value, using '%s'\n", value, FieldDefaultStr(field));
    return FieldDefaultStr(field);
}

// only escape characters which are significant to SquareTreeParser:
// newlines and leading/trailing whitespace (and escape characters)
static bool NeedsEscaping(Str s) {
    if (len(s) == 0) {
        return false;
    }
    return str::IsWs(s.s[0]) || str::IsWs(s.s[s.len - 1]) || str::ContainsCharAny(s, StrL("\n\r$"));
}

static void EscapeStr(str::Builder& out, Str s) {
    ReportIf(!NeedsEscaping(s));
    if (str::IsWs(s.s[0]) && s.s[0] != '\n' && s.s[0] != '\r') {
        out.AppendChar('$');
    }
    for (int i = 0; i < s.len; i++) {
        char c = s.s[i];
        switch (c) {
            case '$':
                out.Append(StrL("$$"));
                break;
            case '\n':
                out.Append(StrL("$n"));
                break;
            case '\r':
                out.Append(StrL("$r"));
                break;
            default:
                out.AppendChar(c);
        }
    }
    if (str::IsWs(s.s[s.len - 1])) {
        out.AppendChar('$');
    }
}

void AppendEscapedSetting(str::Builder& out, Str value) {
    if (NeedsEscaping(value)) {
        EscapeStr(out, value);
    } else {
        out.Append(value);
    }
}

static Str UnescapeStr(Str s) {
    if (str::IsNull(s)) {
        return {};
    }
    if (!str::ContainsChar(s, '$')) {
        return str::Dup(s);
    }

    // Unescaped result is never longer than input; TakeStr copies off the temp scratch.
    char* retScratch = (char*)AllocTemp(s.len + 1);
    str::Builder ret;
    ret.UseExternalBuffer(Str(retScratch, s.len + 1));
    int off = 0;
    if (s.s[0] == '$' && s.len > 1 && str::IsWs(s.s[1])) {
        off = 1; // leading whitespace
    }
    for (int i = off; i < s.len; i++) {
        char c = s.s[i];
        if (c != '$') {
            ret.AppendChar(c);
            continue;
        }
        if (++i >= s.len) {
            break;
        }
        switch (s.s[i]) {
            case '$':
                ret.AppendChar('$');
                break;
            case 'n':
                ret.AppendChar('\n');
                break;
            case 'r':
                ret.AppendChar('\r');
                break;
            default:
                // keep all other instances of the escape character
                ret.AppendChar('$');
                ret.AppendChar(s.s[i]);
                break;
        }
    }
    return ret.TakeStr();
}

// string arrays are serialized by quoting strings containing spaces
// or quotation marks (doubling quotation marks within quotes);
// this is simpler than full command line serialization as read by ParseCmdLine
static Str SerializeUtf8StringArray(const Vec<Str>* strArray) {
    // Typical open-file history / recent lists fit in a few KB; grow if not.
    char serializedScratch[1024]{};
    str::Builder serialized;
    serialized.UseExternalBuffer(Str(serializedScratch, sizeofi(serializedScratch)));

    for (int i = 0; i < len(*strArray); i++) {
        if (i > 0) {
            serialized.AppendChar(' ');
        }
        Str str = (*strArray)[i];
        bool needsQuotes = len(str) == 0;
        for (int j = 0; str && !needsQuotes && j < str.len; j++) {
            char c = str.s[j];
            needsQuotes = str::IsWs(c) || '"' == c;
        }
        if (!needsQuotes) {
            serialized.Append(str);
        } else {
            serialized.AppendChar('"');
            for (int j = 0; str && j < str.len; j++) {
                char c = str.s[j];
                if ('"' == c) {
                    serialized.AppendChar('"');
                }
                serialized.AppendChar(c);
            }
            serialized.AppendChar('"');
        }
    }

    return serialized.TakeStr();
}

static int SkipNonWhitespaceOff(Str s, int off) {
    Str rest = Str(s.s + off, s.len - off);
    return off + str::TrimNonWs(rest);
}

static int SkipWhitespaceOff(Str s, int off) {
    Str rest = Str(s.s + off, s.len - off);
    return off + str::TrimWs(rest);
}

static void DeserializeUtf8StringArray(Vec<Str>* strArray, Str serialized) {
    int off = 0;

    for (;;) {
        off = SkipWhitespaceOff(serialized, off);
        if (off >= serialized.len) {
            return;
        }
        if ('"' == serialized.s[off]) {
            // One quoted token per loop iteration; most paths fit in 256.
            char partScratch[256]{};
            str::Builder part;
            part.UseExternalBuffer(Str(partScratch, sizeofi(partScratch)));
            for (off++; off < serialized.len;) {
                if (serialized.s[off] == '"' && (off + 1 >= serialized.len || serialized.s[off + 1] != '"')) {
                    break;
                }
                if (serialized.s[off] == '"') {
                    off++;
                }
                part.AppendChar(serialized.s[off]);
                off++;
            }
            VecAppend(*strArray, part.TakeStr());
            if (off < serialized.len && '"' == serialized.s[off]) {
                off++;
            }
        } else {
            int end = SkipNonWhitespaceOff(serialized, off);
            VecAppend(*strArray, str::Dup(Str(serialized.s + off, end - off)));
            off = end;
        }
    }
}

static void FreeUtf8StringArray(Vec<Str>* strArray) {
    if (!strArray) {
        return;
    }
    for (int i = 0; i < len(*strArray); i++) {
        str::Free((*strArray)[i]);
    }
    delete strArray;
}

static void FreeArray(Vec<void*>* array, const FieldInfo& field) {
    if (!array) {
        return;
    }
    const auto* structInfo = GetSubstruct(field);
    for (auto* el : *array) {
        FreeStruct(structInfo, el);
    }
    delete array;
}

static bool IsCompactable(const StructInfo* info) {
    for (size_t i = 0; i < info->fieldCount; i++) {
        switch (info->fields[i].type) {
            case SettingType::Bool:
            case SettingType::Int:
            case SettingType::Float:
            case SettingType::Color:
                continue;
            default:
                return false;
        }
    }
    return info->fieldCount > 0;
}

static_assert(sizeof(float) == sizeof(int),
              "FloatArray and IntArray share Vec<int> code and require equal element size");

static bool SerializeField(str::Builder& out, const u8* base, const FieldInfo& field) {
    const u8* fieldPtr = base + field.offset;

    switch (field.type) {
        case SettingType::Bool:
            out.Append(*(bool*)fieldPtr ? StrL("true") : StrL("false"));
            return true;
        case SettingType::Int:
            out.Append(fmt("%d", *(int*)fieldPtr));
            return true;
        case SettingType::Float:
            out.Append(fmt("%g", *(float*)fieldPtr));
            return true;
        case SettingType::String:
        case SettingType::Color: {
            Str str = field.type == SettingType::String ? *(Str*)fieldPtr : ((ParsedColor*)fieldPtr)->s;
            if (len(str) == 0) {
                return false; // skip empty strings
            }
            AppendEscapedSetting(out, str);
            return true;
        }
        case SettingType::Compact:
            ReportIf(!IsCompactable(GetSubstruct(field)));
            for (size_t i = 0; i < GetSubstruct(field)->fieldCount; i++) {
                if (i > 0) {
                    out.AppendChar(' ');
                }
                SerializeField(out, fieldPtr, GetSubstruct(field)->fields[i]);
            }
            return true;
        case SettingType::FloatArray:
        case SettingType::IntArray: {
            FieldInfo info{};
            info.type = field.type == SettingType::FloatArray ? SettingType::Float : SettingType::Int;
            Vec<int>& v = **(Vec<int>**)fieldPtr;
            for (int i = 0; i < len(v); i++) {
                if (i > 0) {
                    out.AppendChar(' ');
                }
                SerializeField(out, (const u8*)&v[i], info);
            }
            // prevent empty arrays from being replaced with the defaults
            return len(v) > 0 || field.value != 0;
        }
        case SettingType::ColorArray:
        case SettingType::StringArray: {
            Str serialized = SerializeUtf8StringArray(*(Vec<Str>**)fieldPtr);
            if (!NeedsEscaping(serialized)) {
                out.Append(serialized);
            } else {
                EscapeStr(out, serialized);
            }
            str::Free(serialized);
            // prevent empty arrays from being replaced with the defaults
            return len(**(Vec<Str>**)fieldPtr) > 0 || field.value != 0;
        }
        default:
            ReportIf(true);
            return false;
    }
}

// boolean true are "true", "yes" and any non-zero integer
bool ParseSettingBool(Str value) {
    if (str::IsNull(value)) {
        return false;
    }
    if (str::StartsWithI(value, StrL("true")) && (value.len <= 4 || str::IsWs(value.s[4]))) {
        return true;
    }
    if (str::StartsWithI(value, StrL("yes")) && (value.len <= 3 || str::IsWs(value.s[3]))) {
        return true;
    }

    int i = ParseInt(value);
    return i != 0;
}

static bool ParseSettingsFloat(Str s, float* value) {
    // Older builds could write the user locale's decimal comma.
    Str num(s.s, SkipNonWhitespaceOff(s, 0));
    if (str::ContainsChar(num, ',') && !str::ContainsChar(num, '.')) {
        s = str::ReplaceTemp(num, StrL(","), StrL("."));
    }
    float parsed = 0;
    if (str::IsNull(str::Parse(s, "%f", &parsed)) || !isfinite(parsed)) {
        return false;
    }
    *value = parsed;
    return true;
}

void DeserializeSettingField(const FieldInfo& field, u8* base, Str value) {
    u8* fieldPtr = base + field.offset;

    switch (field.type) {
        case SettingType::Bool: {
            bool* boolPtr = (bool*)fieldPtr;
            if (!str::IsNull(value)) {
                *boolPtr = ParseSettingBool(value);
            } else {
                *boolPtr = field.value != 0;
            }
            break;
        }

        case SettingType::Int: {
            int* intPtr = (int*)fieldPtr;
            if (!str::IsNull(value)) {
                *intPtr = ParseInt(value);
            } else {
                *intPtr = (int)field.value;
            }
        } break;

        case SettingType::Float: {
            float parsed = 0;
            if (!ParseSettingsFloat(value, &parsed)) {
                ParseSettingsFloat(FieldDefaultStr(field), &parsed);
            }
            *(float*)fieldPtr = parsed;
            break;
        }

        case SettingType::Color: {
            auto* parsed = (ParsedColor*)fieldPtr;
            str::Free(parsed->s);
            if (!str::IsNull(value)) {
                parsed->s = UnescapeStr(value);
            } else {
                parsed->s = str::Dup(FieldDefaultStr(field));
            }
            // the cached parse belonged to the old text
            parsed->wasParsed = false;
            parsed->parsedOk = false;
        } break;

        case SettingType::String: {
            Str* strPtr = (Str*)fieldPtr;
            str::Free(*strPtr);
            if (!str::IsNull(value)) {
                Str s = UnescapeStr(value);
                Str valid = ValidEnumValue(field, s);
                if (valid.s != s.s) {
                    str::Free(s);
                    s = str::Dup(valid);
                }
                *strPtr = s;
            } else {
                *strPtr = str::Dup(FieldDefaultStr(field));
            }
        } break;

        case SettingType::Compact:
            ReportIf(!IsCompactable(GetSubstruct(field)));
            {
                int off = 0;
                for (size_t i = 0; i < GetSubstruct(field)->fieldCount; i++) {
                    Str token;
                    if (!str::IsNull(value)) {
                        off = SkipWhitespaceOff(value, off);
                        int end = SkipNonWhitespaceOff(value, off);
                        token = off < end ? Str(value.s + off, end - off) : Str{};
                        off = end;
                    }
                    DeserializeSettingField(GetSubstruct(field)->fields[i], fieldPtr, token);
                }
            }
            break;
        case SettingType::FloatArray: {
            Str src = !str::IsNull(value) ? value : FieldDefaultStr(field);
            Vec<float>* v = *(Vec<float>**)fieldPtr;
            delete v;
            v = new Vec<float>();
            *(Vec<float>**)fieldPtr = v;
            int off = SkipWhitespaceOff(src, 0);
            while (off < len(src)) {
                int end = SkipNonWhitespaceOff(src, off);
                float parsed = 0;
                if (ParseSettingsFloat(Str(src.s + off, end - off), &parsed)) {
                    VecAppend(*v, parsed);
                }
                off = SkipWhitespaceOff(src, end);
            }
        } break;
        case SettingType::IntArray: {
            Str src = !str::IsNull(value) ? value : FieldDefaultStr(field);
            Vec<int>* v = *(Vec<int>**)fieldPtr;
            delete v;
            v = new Vec<int>();
            *(Vec<int>**)fieldPtr = v;
            int off = 0;
            while (src && off < src.len) {
                VecAppend(*v, ParseInt(Str(src.s + off, src.len - off)));
                off = SkipNonWhitespaceOff(src, off);
                off = SkipWhitespaceOff(src, off);
            }
        } break;
        case SettingType::ColorArray:
        case SettingType::StringArray: {
            Vec<Str>* v = *(Vec<Str>**)fieldPtr;
            FreeUtf8StringArray(v);
            v = new Vec<Str>();
            *(Vec<Str>**)fieldPtr = v;
            if (!str::IsNull(value)) {
                Str unescaped = UnescapeStr(value);
                DeserializeUtf8StringArray(v, unescaped);
                str::Free(unescaped);
            } else if (field.value) {
                DeserializeUtf8StringArray(v, FieldDefaultStr(field));
            }
        } break;
        default:
            ReportIf(true);
    }
}

static inline void Indent(str::Builder& out, int indent) {
    while (indent-- > 0) {
        out.AppendChar('\t');
    }
}

static void MarkFieldKnown(SquareTreeNode* node, Str fieldName, SettingType type) {
    if (!node) {
        return;
    }
    int off = 0;
    if (SettingType::Struct == type || SettingType::StructPtr == type) {
        if (node->GetChild(fieldName, &off)) {
            node->RemoveDataAt(off - 1);
        }
    } else if (SettingType::Array == type) {
        while (node->GetChild(fieldName, &off)) {
            node->RemoveDataAt(off - 1);
            off--;
        }
    } else {
        Str value = node->GetValue(fieldName, &off);
        if (!str::IsNull(value)) {
            node->RemoveDataAt(off - 1);
        }
    }
}

// If the struct defines a Bool field named IsTemporary and it is true, the
// element is session-only and must not be written (e.g. search-start favorites).
static bool StructIsTemporary(const StructInfo* info, const void* data) {
    if (!info || !data || !info->couldBeTemporary) {
        return false;
    }
    const char* fieldName = info->fieldNames;
    for (size_t i = 0; i < info->fieldCount; i++, fieldName += len(fieldName) + 1) {
        const FieldInfo& field = info->fields[i];
        if (field.type != SettingType::Bool) {
            continue;
        }
        if (!str::Eq(Str(fieldName), StrL("IsTemporary"))) {
            continue;
        }
        return *(const bool*)((const u8*)data + field.offset);
    }
    return false;
}

static void SerializeStructRec(str::Builder& out, const StructInfo* info, const void* data, SquareTreeNode* prevNode,
                               SerializeOpt opt, int indent = 0) {
    const u8* base = (const u8*)data;
    const char* fieldName = info->fieldNames;
    for (size_t i = 0; i < info->fieldCount; i++, fieldName += len(fieldName) + 1) {
        const FieldInfo& field = info->fields[i];
        Str fieldNameStr = Str(fieldName);
        ReportIf(str::ContainsCharAny(fieldNameStr, StrL("=:[]")) || NeedsEscaping(fieldNameStr));
        // Never write IsTemporary itself; it only gates array-element omission.
        if (SettingType::Bool == field.type && str::Eq(fieldNameStr, StrL("IsTemporary"))) {
            MarkFieldKnown(prevNode, fieldNameStr, field.type);
            continue;
        }
        if (SettingType::Struct == field.type) {
            Indent(out, indent);
            out.Append(fieldNameStr);
            out.Append(StrL(" [\r\n"));
            SerializeStructRec(out, GetSubstruct(field), base + field.offset,
                               prevNode ? prevNode->GetChild(fieldNameStr) : nullptr, opt, indent + 1);
            Indent(out, indent);
            out.Append(StrL("]\r\n"));
        } else if (SettingType::StructPtr == field.type) {
            // an optional sub-struct: nothing is written when it isn't set
            const void* sub = *(void* const*)(base + field.offset);
            if (sub) {
                Indent(out, indent);
                out.Append(fieldNameStr);
                out.Append(StrL(" [\r\n"));
                SerializeStructRec(out, GetSubstruct(field), sub, prevNode ? prevNode->GetChild(fieldNameStr) : nullptr,
                                   opt, indent + 1);
                Indent(out, indent);
                out.Append(StrL("]\r\n"));
            }
        } else if (SettingType::Array == field.type) {
            Indent(out, indent);
            out.Append(fieldNameStr);
            out.Append(StrL(" [\r\n"));
            Vec<void*>* array = *(Vec<void*>**)(base + field.offset);
            if (array && len(*array) > 0) {
                const StructInfo* elemInfo = GetSubstruct(field);
                for (int j = 0; j < len(*array); j++) {
                    void* elem = (*array)[j];
                    if (StructIsTemporary(elemInfo, elem)) {
                        continue;
                    }
                    Indent(out, indent + 1);
                    out.Append(StrL("[\r\n"));
                    SerializeStructRec(out, elemInfo, elem, nullptr, opt, indent + 2);
                    Indent(out, indent + 1);
                    out.Append(StrL("]\r\n"));
                }
            }
            Indent(out, indent);
            out.Append(StrL("]\r\n"));
        } else if (SettingType::Comment == field.type) {
            if (field.value) {
                Indent(out, indent);
                out.Append(StrL("# "));
                out.Append(FieldDefaultStr(field));
            }
            out.Append(StrL("\r\n"));
        } else if (field.secret && opt == SerializeOpt::NoSecrets) {
            // dropped; marked known below so a copy in prevData isn't kept either
        } else {
            int offset = len(out);
            Indent(out, indent);
            out.Append(fieldNameStr);
            out.Append(StrL(" = "));
            bool keep = SerializeField(out, base, field);
            if (keep) {
                out.Append(StrL("\r\n"));
            } else {
                out.RemoveAt(offset, len(out) - offset);
            }
        }
        MarkFieldKnown(prevNode, fieldNameStr, field.type);
    }
    SerializeSquareTreeNode(out, prevNode, StrL("\t"), StrL("\r\n"), indent);
}

static void* DeserializeStructRec(const StructInfo* info, SquareTreeNode* node, u8* base, bool useDefaults) {
    if (!base) {
        base = AllocArray<u8>(info->structSize);
    }

    const char* fieldName = info->fieldNames;
    for (size_t i = 0; i < info->fieldCount; i++, fieldName += len(fieldName) + 1) {
        const FieldInfo& field = info->fields[i];
        u8* fieldPtr = base + field.offset;
        Str fieldNameStr = Str(fieldName);
        if (SettingType::Struct == field.type) {
            SquareTreeNode* child = node ? node->GetChild(fieldNameStr) : nullptr;
            DeserializeStructRec(GetSubstruct(field), child, fieldPtr, useDefaults);
        } else if (SettingType::StructPtr == field.type) {
            SquareTreeNode* child = node ? node->GetChild(fieldNameStr) : nullptr;
            const StructInfo* substruct = GetSubstruct(field);
            void** pptr = (void**)fieldPtr;
            if (child) {
                if (*pptr) {
                    DeserializeStructRec(substruct, child, (u8*)*pptr, useDefaults);
                } else {
                    *pptr = DeserializeStructRec(substruct, child, nullptr, true);
                }
            } else if (useDefaults && *pptr) {
                // the block is gone from the data: unset it again
                FreeStruct(substruct, *pptr);
                *pptr = nullptr;
            }
        } else if (SettingType::Array == field.type) {
            SquareTreeNode *parent = node, *child = nullptr;
            if (parent) {
                child = parent->GetChild(fieldNameStr);
            }
            if (parent && child != nullptr && (0 == len(child->data) || child->GetChild(StrL("")))) {
                parent = child;
                fieldName += len(fieldName);
                fieldNameStr = Str(fieldName);
            }
            if (child || useDefaults || !*(Vec<void*>**)fieldPtr) {
                Vec<void*>* array = new Vec<void*>();
                int idx = 0;
                while (parent) {
                    child = parent->GetChild(fieldNameStr, &idx);
                    if (child == nullptr) {
                        break;
                    }
                    void* v = DeserializeStructRec(GetSubstruct(field), child, nullptr, true);
                    VecAppend(*array, v);
                }
                FreeArray(*(Vec<void*>**)fieldPtr, field);
                *(Vec<void*>**)fieldPtr = array;
            }
        } else if (field.type != SettingType::Comment) {
            Str value = node ? node->GetValue(fieldNameStr) : Str{};
            if (useDefaults || !str::IsNull(value)) {
                DeserializeSettingField(field, base, value);
            }
        }
    }
    return base;
}

Str SerializeStruct(const StructInfo* info, const void* strct, Str prevData, SerializeOpt opt,
                    SeqStrings obsoleteKeys) {
    str::Builder out;
    // UTF-8 BOM and CRLF. Windows 7 Notepad only breaks lines on CRLF and
    // only treats the file as UTF-8 when a BOM is present (issue #6264).
    out.Append(StrL(kUtf8Bom));
    SquareTreeNode* root = ParseSquareTree(prevData);
    // Preserve unknown fields except for keys the caller has migrated.
    for (Str obsoleteKey = SeqStrFirst(obsoleteKeys); root && len(obsoleteKey); obsoleteKey = SeqStrNext(obsoleteKey)) {
        SquareTreeNode* node = root;
        Str key = obsoleteKey;
        int dot = str::IndexOfChar(obsoleteKey, '.');
        if (dot >= 0) {
            node = root->GetChild(Str(obsoleteKey.s, dot));
            key = Str(obsoleteKey.s + dot + 1, len(obsoleteKey) - dot - 1);
        }
        int off = 0;
        while (node && !str::IsNull(node->GetValue(key, &off))) {
            node->RemoveDataAt(--off);
        }
    }
    SerializeStructRec(out, info, strct, root, opt);
    delete root;
    return out.TakeStr();
}

void* DeserializeStruct(const StructInfo* info, Str data, void* strct) {
    SquareTreeNode* root = ParseSquareTree(data);
    auto* res = DeserializeStructRec(info, root, (u8*)strct, !strct);
    delete root;
    return res;
}

static void FreeStructData(const StructInfo* info, u8* base) {
    for (size_t i = 0; i < info->fieldCount; i++) {
        const FieldInfo& field = info->fields[i];
        u8* fieldPtr = base + field.offset;
        switch (field.type) {
            case SettingType::Bool:
            case SettingType::Int:
            case SettingType::Float:
            case SettingType::Comment:
                // nothing to free
                break;
            case SettingType::Compact:
            case SettingType::Struct: {
                const StructInfo* substruct = GetSubstruct(field);
                FreeStructData(substruct, fieldPtr);
                break;
            }
            case SettingType::StructPtr: {
                void** pptr = (void**)fieldPtr;
                if (*pptr) {
                    FreeStruct(GetSubstruct(field), *pptr);
                    *pptr = nullptr;
                }
                break;
            }
            case SettingType::Array: {
                Vec<void*>* array = *(Vec<void*>**)fieldPtr;
                FreeArray(array, field);
                break;
            }
            case SettingType::Color: {
                FreeColorText(*(ParsedColor*)fieldPtr);
                break;
            }
            case SettingType::String: {
                Str* str = (Str*)fieldPtr;
                str::Free(*str);
                str->s = nullptr;
                str->len = 0;
                break;
            }
            case SettingType::FloatArray:
            case SettingType::IntArray: {
                Vec<int>* vec = *((Vec<int>**)fieldPtr);
                delete vec;
                break;
            }
            case SettingType::StringArray:
            case SettingType::ColorArray: {
                Vec<Str>* strArray = *(Vec<Str>**)fieldPtr;
                FreeUtf8StringArray(strArray);
                break;
            }
            default:
                break;
        }
    }
}

void FreeStruct(const StructInfo* info, void* strct) {
    if (!strct) {
        return;
    }
    FreeStructData(info, (u8*)strct);
    free(strct);
}
