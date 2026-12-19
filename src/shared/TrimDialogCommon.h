/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
// The manual trim dialog's model, shared by both apps: which pages are
// sampled, what a press on a sample means. Each app draws and runs the dialog.

// up to this many sample pages are shown
constexpr int kTrimMaxSamples = 4;
// the most of a page either band can cover (DisplayModel::SetManualTrim's limit)
constexpr float kTrimMaxFrac = 0.45f;
// a press in the top third of a sample moves the top band, in the bottom third
// the bottom band; the middle does nothing, so a stray click in the text can't
// crop half the page away
constexpr float kTrimTopThird = 1.0f / 3.0f;
constexpr float kTrimBottomThird = 2.0f / 3.0f;
// a sample is drawn about this tall (96 dpi px)
constexpr int kTrimSampleDy = 300;

enum class TrimBand {
    None,
    Top,
    Bottom
};

// Samples spread through the document rather than the first few: the front
// matter of a book usually has no running header. Returns how many.
inline int TrimSamplePages(int nPages, int out[kTrimMaxSamples]) {
    if (nPages < 1) {
        return 0;
    }
    int want = nPages < kTrimMaxSamples ? nPages : kTrimMaxSamples;
    int n = 0;
    for (int i = 0; i < want; i++) {
        int pageNo = 1 + (int)(((i * 2 + 1) * (i64)nPages) / (want * 2));
        if (pageNo < 1) {
            pageNo = 1;
        }
        if (pageNo > nPages) {
            pageNo = nPages;
        }
        // a short document can map two samples to one page
        bool dup = false;
        for (int j = 0; j < n; j++) {
            dup = dup || out[j] == pageNo;
        }
        if (!dup) {
            out[n++] = pageNo;
        }
    }
    return n;
}

inline float TrimClampFrac(float v) {
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    return v > kTrimMaxFrac ? kTrimMaxFrac : v;
}

// `rel`: where in a sample the press is, 0 = top edge, 1 = bottom edge. The
// band's new depth goes to *frac.
inline TrimBand TrimBandAtRel(float rel, float* frac) {
    if (rel < 0.0f || rel > 1.0f) {
        return TrimBand::None;
    }
    if (rel < kTrimTopThird) {
        *frac = TrimClampFrac(rel);
        return TrimBand::Top;
    }
    if (rel > kTrimBottomThird) {
        *frac = TrimClampFrac(1.0f - rel);
        return TrimBand::Bottom;
    }
    return TrimBand::None;
}
