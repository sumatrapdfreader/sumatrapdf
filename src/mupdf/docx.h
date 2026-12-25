// DOCX to HTML for the HTML document handler. See docs/docx-rendering-plan.md.
#ifndef SUMATRA_DOCX_H
#define SUMATRA_DOCX_H

#include "mupdf/fitz.h"

#ifdef __cplusplus
extern "C" {
#endif

// The whole HTML document for a DOCX, NULL if the package isn't one (XLSX,
// PPTX, HWPX). The package is buf, or zip if buf is NULL.
fz_buffer* docx_to_html(fz_context* ctx, fz_buffer* buf, fz_archive* zip);

// Paper size of the first section in points. 0 if stm isn't a DOCX or has none.
// Leaves stm where it was.
int docx_page_size(fz_context* ctx, fz_stream* stm, float* w, float* h);

#ifdef __cplusplus
}
#endif

#endif
