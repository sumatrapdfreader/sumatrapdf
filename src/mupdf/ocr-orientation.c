#include "mupdf/fitz.h"
#include "allheaders.h"
#include "../../ext/mupdf/source/fitz/leptonica-wrap.h"

static float find_ocr_skew(PIX* bits, float* confidence) {
    l_float32 skew = 0;
    if (pixFindSkewSweepAndSearchScore(bits, &skew, confidence, NULL, 4, 2, 0, 10, 1, 0.1f)) *confidence = 0;
    return skew;
}

/* Leptonica's caller serializes access and indicates whether the OCR writer
 * already owns the allocator for this context. */
float sumatra_ocr_rotation(fz_context* ctx, const fz_pixmap* image, int allocator_active) {
    PIX* bits;
    l_float32 angle = 0;
    if (image->w < 32 || image->h < 32) return 0;
    if (!allocator_active) fz_set_leptonica_mem(ctx);
    bits = pixCreate(image->w, image->h, 1);
    if (bits) {
        for (int y = 0; y < image->h; ++y) {
            const unsigned char* src = image->samples + (size_t)y * image->stride;
            l_uint32* dst = pixGetData(bits) + (size_t)y * pixGetWpl(bits);
            for (int x = 0; x < image->w; ++x)
                if (src[x] < 160) SET_DATA_BIT(dst, x);
        }
        l_float32 up = 0, left = 0;
        pixOrientDetect(bits, &up, &left, 24, 0);
        /* A low or ambiguous score leaves the orientation alone. */
        int turns = 0;
        if (fabsf(left) >= 5 && fabsf(left) > 2.5f * fabsf(up))
            turns = left > 0 ? 1 : -1;
        else if (up <= -5 && -up > 2.5f * fabsf(left))
            turns = 2;
        l_float32 confidence = 0;
        l_float32 skew = find_ocr_skew(bits, &confidence);
        if (turns == 1 || turns == -1) {
            /* Confirm that the proposed rotation gives stronger text baselines. */
            PIX* upright = pixRotateOrth(bits, (turns + 4) % 4);
            l_float32 other_confidence = 0;
            l_float32 other_skew = upright ? find_ocr_skew(upright, &other_confidence) : 0;
            pixDestroy(&upright);
            if (other_confidence > confidence + 1.5f && other_confidence >= 3) {
                skew = other_skew;
                confidence = other_confidence;
            } else
                turns = 0;
        }
        angle = 90 * turns;
        if (confidence >= 3 && fabsf(skew) >= 0.6f && fabsf(skew) <= 10) angle += skew;
        pixDestroy(&bits);
    }
    if (!allocator_active) fz_clear_leptonica_mem(ctx);
    return angle;
}
