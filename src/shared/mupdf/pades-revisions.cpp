/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "mupdf/pdf.h"
#include "pades-revisions.h"

constexpr int kMaxValidationDepth = 32;

static bool PdfTailWhitespace(char c) {
    return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

static bool HasName(fz_context* ctx, pdf_obj* obj, const char* name) {
    return pdf_is_name(ctx, obj) && strcmp(pdf_to_name(ctx, obj), name) == 0;
}

// Find the xref named by the EOF inside the signed byte range. The signature
// object itself may have been rewritten in a later revision.
static int64_t SignedXrefOffset(fz_context* ctx, pdf_document* doc, int64_t end) {
    char tail[256]{};
    constexpr int64_t capacity = sizeof(tail) - 1;
    int64_t start = end > capacity ? end - capacity : 0;
    size_t tailLen = (size_t)(end - start);
    fz_seek(ctx, doc->file, start, 0);
    if (fz_read(ctx, doc->file, (uint8_t*)tail, tailLen) != tailLen) {
        return 0;
    }
    constexpr char marker[] = "startxref";
    constexpr int markerLen = sizeof(marker) - 1;
    if (tailLen <= markerLen) {
        return 0;
    }
    const char* xref = tail + tailLen - markerLen;
    while (xref > tail && memcmp(xref, marker, markerLen) != 0) {
        xref--;
    }
    if (memcmp(xref, marker, markerLen) != 0 || !PdfTailWhitespace(xref[markerLen])) {
        return 0;
    }
    char* rest = nullptr;
    int64_t offset = strtoll(xref + markerLen, &rest, 10);
    while (PdfTailWhitespace(*rest)) {
        rest++;
    }
    if (strncmp(rest, "%%EOF", 5) != 0) {
        return 0;
    }
    rest += 5;
    while (PdfTailWhitespace(*rest)) {
        rest++;
    }
    return rest == tail + tailLen && offset > 0 && offset < end ? offset : 0;
}

static bool SameDictExcept(fz_context* ctx, pdf_obj* a, pdf_obj* b, const char* const* except) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < pdf_dict_len(ctx, a); i++) {
            pdf_obj* key = pdf_dict_get_key(ctx, a, i);
            if (pdf_objcmp(ctx, pdf_dict_get_val(ctx, a, i), pdf_dict_get(ctx, b, key)) == 0) {
                continue;
            }
            const char* const* allowed = except;
            while (*allowed && strcmp(pdf_to_name(ctx, key), *allowed) != 0) {
                allowed++;
            }
            if (!*allowed) {
                return false;
            }
        }
        pdf_obj* tmp = a;
        a = b;
        b = tmp;
    }
    return true;
}

// Only new indirect objects are admitted as children of validation data.
// An existing object could also be used by a page or another document feature.
static bool MarkValidationObjects(fz_context* ctx, pdf_obj* obj, int oldSize, int size, uint8_t* allowed, int depth) {
    int num = pdf_to_num(ctx, obj);
    if (num > 0) {
        if (num < oldSize) {
            return true;
        }
        if (num >= size) {
            return false;
        }
        if (allowed[num]) {
            return true;
        }
        allowed[num] = 1;
        obj = pdf_resolve_indirect(ctx, obj);
    }
    if (depth == 0) {
        return false;
    }
    for (int i = 0; i < pdf_array_len(ctx, obj); i++) {
        if (!MarkValidationObjects(ctx, pdf_array_get(ctx, obj, i), oldSize, size, allowed, depth - 1)) {
            return false;
        }
    }
    for (int i = 0; i < pdf_dict_len(ctx, obj); i++) {
        if (!MarkValidationObjects(ctx, pdf_dict_get_val(ctx, obj, i), oldSize, size, allowed, depth - 1)) {
            return false;
        }
    }
    return true;
}

static bool AddedTimestampField(fz_context* ctx, pdf_obj* field, int oldSize) {
    static const char* const keys[] = {"Type", "Subtype", "FT", "T", "Rect", "F", "P", "V", "AP", "DR", nullptr};
    pdf_obj* value = pdf_dict_get(ctx, field, PDF_NAME(V));
    if (pdf_to_num(ctx, field) < oldSize || !pdf_is_dict(ctx, value) ||
        !HasName(ctx, pdf_dict_get(ctx, value, PDF_NAME(Type)), "DocTimeStamp") ||
        !HasName(ctx, pdf_dict_get(ctx, value, PDF_NAME(SubFilter)), "ETSI.RFC3161") ||
        !pdf_dict_get(ctx, value, PDF_NAME(Contents)) || pdf_dict_get(ctx, field, PDF_NAME(FT)) != PDF_NAME(Sig) ||
        !SameDictExcept(ctx, field, nullptr, keys)) {
        return false;
    }
    pdf_obj* rect = pdf_dict_get(ctx, field, PDF_NAME(Rect));
    return pdf_array_len(ctx, rect) == 4 && fz_is_empty_rect(pdf_to_rect(ctx, rect));
}

static bool ValidationExtensions(fz_context* ctx, pdf_obj* oldExt, pdf_obj* ext) {
    static const char* const keys[] = {"ESIC", "ADBE", nullptr};
    static const char* const versionKeys[] = {"BaseVersion", "ExtensionLevel", nullptr};
    if (pdf_objcmp(ctx, oldExt, ext) == 0) {
        return true;
    }
    if (pdf_is_indirect(ctx, ext) || !pdf_is_dict(ctx, ext) || !SameDictExcept(ctx, oldExt, ext, keys)) {
        return false;
    }
    for (int i = 0; keys[i]; i++) {
        pdf_obj* prior = pdf_dict_gets(ctx, oldExt, keys[i]);
        pdf_obj* value = pdf_dict_gets(ctx, ext, keys[i]);
        if (pdf_objcmp(ctx, prior, value) == 0) {
            continue;
        }
        if (prior || !value || pdf_is_indirect(ctx, value) || !SameDictExcept(ctx, value, nullptr, versionKeys) ||
            !HasName(ctx, pdf_dict_gets(ctx, value, "BaseVersion"), "1.7") ||
            pdf_to_int(ctx, pdf_dict_gets(ctx, value, "ExtensionLevel")) != (i == 0 ? 2 : 8)) {
            return false;
        }
    }
    return true;
}

static bool SameRewrittenObject(fz_context* ctx, pdf_document* doc, int num, int rev) {
    pdf_obj* current = nullptr;
    pdf_obj* old = nullptr;
    bool same = false;
    fz_var(current);
    fz_var(old);
    fz_try(ctx) {
        current = pdf_load_object(ctx, doc, num);
        if (!pdf_obj_num_is_stream(ctx, doc, num)) {
            doc->xref_base = rev + 1;
            old = pdf_load_object(ctx, doc, num);
            same = !pdf_obj_num_is_stream(ctx, doc, num) && pdf_objcmp(ctx, old, current) == 0;
        }
    }
    fz_always(ctx) {
        doc->xref_base = rev;
        pdf_drop_obj(ctx, current);
        pdf_drop_obj(ctx, old);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return same;
}

static bool ValidationRevision(fz_context* ctx, pdf_document* doc, int rev, int64_t signedEnd, int64_t xrefOffset,
                               uint8_t* allowed, bool& hasValidation) {
    static const char* const catalogKeys[] = {"DSS", "AcroForm", "Extensions", nullptr};
    static const char* const dssKeys[] = {"Type", "Certs", "CRLs", "OCSPs", "VRI", nullptr};
    static const char* const formKeys[] = {"Fields", nullptr};
    pdf_xref& section = doc->xref_sections[rev];
    doc->xref_base = rev;
    int size = pdf_xref_len(ctx, doc);
    memset(allowed, 0, size);

    doc->xref_base = rev + 1;
    pdf_obj* oldTrailer = pdf_trailer(ctx, doc);
    int oldSize = pdf_xref_len(ctx, doc);
    pdf_obj* oldRoot = pdf_resolve_indirect(ctx, pdf_dict_get(ctx, oldTrailer, PDF_NAME(Root)));
    pdf_obj* oldForm = pdf_resolve_indirect(ctx, pdf_dict_get(ctx, oldRoot, PDF_NAME(AcroForm)));
    pdf_obj* oldFields = pdf_resolve_indirect(ctx, pdf_dict_get(ctx, oldForm, PDF_NAME(Fields)));
    pdf_obj* oldDssRef = pdf_dict_gets(ctx, oldRoot, "DSS");
    pdf_obj* oldDss = pdf_resolve_indirect(ctx, oldDssRef);
    pdf_obj* oldExt = pdf_dict_gets(ctx, oldRoot, "Extensions");
    doc->xref_base = rev;

    pdf_obj* trailer = pdf_trailer(ctx, doc);
    pdf_obj* root = pdf_dict_get(ctx, trailer, PDF_NAME(Root));
    int rootNum = pdf_to_num(ctx, root);
    if (oldSize <= 0 || rootNum <= 0 || rootNum >= oldSize || oldSize > size || !pdf_is_dict(ctx, oldRoot) ||
        !pdf_is_dict(ctx, root) || pdf_is_stream(ctx, root) ||
        pdf_objcmp(ctx, root, pdf_dict_get(ctx, oldTrailer, PDF_NAME(Root))) ||
        pdf_objcmp(ctx, pdf_dict_get(ctx, trailer, PDF_NAME(Encrypt)),
                   pdf_dict_get(ctx, oldTrailer, PDF_NAME(Encrypt))) ||
        pdf_objcmp(ctx, pdf_dict_get(ctx, trailer, PDF_NAME(Info)), pdf_dict_get(ctx, oldTrailer, PDF_NAME(Info))) ||
        pdf_objcmp(ctx, pdf_array_get(ctx, pdf_dict_get(ctx, trailer, PDF_NAME(ID)), 0),
                   pdf_array_get(ctx, pdf_dict_get(ctx, oldTrailer, PDF_NAME(ID)), 0)) ||
        !SameDictExcept(ctx, oldRoot, root, catalogKeys) ||
        !ValidationExtensions(ctx, oldExt, pdf_dict_gets(ctx, root, "Extensions"))) {
        return false;
    }
    allowed[rootNum] = 1;

    pdf_obj* dss = pdf_dict_gets(ctx, root, "DSS");
    pdf_obj* store = pdf_resolve_indirect(ctx, dss);
    if (pdf_objcmp(ctx, oldDss, store) != 0 || pdf_objcmp(ctx, oldDssRef, dss) != 0) {
        int num = pdf_to_num(ctx, dss);
        bool existing = num > 0 && num < oldSize;
        if (!pdf_is_dict(ctx, dss) || pdf_is_stream(ctx, dss) || !SameDictExcept(ctx, dss, nullptr, dssKeys) ||
            (existing &&
             (!oldDss || pdf_objcmp(ctx, oldDssRef, dss) ||
              pdf_objcmp(ctx, pdf_dict_get(ctx, oldDss, PDF_NAME(Type)), pdf_dict_get(ctx, store, PDF_NAME(Type))))) ||
            !MarkValidationObjects(ctx, existing ? store : dss, oldSize, size, allowed, kMaxValidationDepth)) {
            return false;
        }
        if (existing) {
            allowed[num] = 1;
        }
        hasValidation = true;
    }

    pdf_obj* form = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
    pdf_obj* fields = pdf_dict_get(ctx, form, PDF_NAME(Fields));
    int count = pdf_array_len(ctx, fields);
    int oldCount = pdf_array_len(ctx, oldFields);
    if (count < oldCount || !SameDictExcept(ctx, oldForm, form, formKeys)) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        pdf_obj* field = pdf_array_get(ctx, fields, i);
        if (i < oldCount) {
            if (pdf_objcmp(ctx, field, pdf_array_get(ctx, oldFields, i))) {
                return false;
            }
        } else {
            if (!AddedTimestampField(ctx, field, oldSize) ||
                !MarkValidationObjects(ctx, field, oldSize, size, allowed, kMaxValidationDepth)) {
                return false;
            }
            hasValidation = true;
        }
    }
    pdf_obj* containers[] = {form, fields};
    for (pdf_obj* obj : containers) {
        int num = pdf_to_num(ctx, obj);
        if (num > 0 && num < size && count > oldCount) {
            allowed[num] = 1;
        }
    }

    for (pdf_xref_subsec* sub = section.subsec; sub; sub = sub->next) {
        for (int i = 0; i < sub->len; i++) {
            int num = sub->start + i;
            pdf_xref_entry& entry = sub->table[i];
            if (num == 0 || !entry.type) {
                continue;
            }
            doc->xref_base = rev + 1;
            pdf_xref_entry* prior = num < oldSize ? pdf_get_xref_entry_no_change(ctx, doc, num) : nullptr;
            doc->xref_base = rev;
            if (prior && prior->type == entry.type && prior->ofs == entry.ofs && prior->gen == entry.gen) {
                continue;
            }
            if (num >= size || entry.type != 'n' || entry.ofs < signedEnd || entry.ofs > xrefOffset ||
                (prior && prior->gen != entry.gen)) {
                return false;
            }
            if (allowed[num]) {
                continue;
            }
            if (entry.ofs == xrefOffset && !prior) {
                pdf_obj* current = pdf_load_object(ctx, doc, num);
                bool isXref = pdf_dict_get(ctx, current, PDF_NAME(Type)) == PDF_NAME(XRef);
                pdf_drop_obj(ctx, current);
                if (isXref) {
                    continue;
                }
            }
            if (!prior || !SameRewrittenObject(ctx, doc, num, rev)) {
                return false;
            }
        }
    }
    return true;
}

int pdf_has_only_validation_updates(fz_context* ctx, pdf_document* doc, int64_t end) {
    if (pdf_was_repaired(ctx, doc) || pdf_count_unsaved_versions(ctx, doc) || doc->num_xref_sections < 2) {
        return false;
    }
    if (end <= 0 || end >= doc->file_size) {
        return false;
    }

    uint8_t* allowed = nullptr;
    bool valid = false;
    int originalBase = 0;
    pdf_start_throw_on_repair(ctx, doc, &originalBase);
    fz_var(allowed);
    fz_var(valid);
    fz_try(ctx) {
        int64_t signedXref = SignedXrefOffset(ctx, doc, end);
        int64_t offset = doc->startxref;
        allowed = (uint8_t*)fz_calloc(ctx, doc->max_xref_len, 1);
        bool hasValidation = false;
        for (int rev = 0; signedXref > 0 && rev + 1 < doc->num_xref_sections && offset >= end; rev++) {
            if (!ValidationRevision(ctx, doc, rev, end, offset, allowed, hasValidation)) {
                break;
            }
            int64_t prior = pdf_to_int64(ctx, pdf_dict_gets(ctx, pdf_trailer(ctx, doc), "Prev"));
            if (prior == signedXref) {
                valid = hasValidation;
                break;
            }
            if (prior < end || prior >= offset) {
                break;
            }
            offset = prior;
        }
    }
    fz_always(ctx) {
        pdf_end_throw_on_repair(ctx, doc, originalBase);
        fz_free(ctx, allowed);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return valid;
}
