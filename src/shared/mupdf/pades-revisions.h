/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PDF_SIGNING_UPDATE_VALIDATION = 1,
    PDF_SIGNING_UPDATE_APPROVAL = 2,
};

int pdf_classify_signing_updates(fz_context*, pdf_document*, int64_t signed_end);

#ifdef __cplusplus
}
#endif
