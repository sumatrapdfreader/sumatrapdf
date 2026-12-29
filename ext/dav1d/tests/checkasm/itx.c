/*
 * Copyright © 2018, VideoLAN and dav1d authors
 * Copyright © 2018, Two Orioles, LLC
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
 * ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "tests/checkasm/internal.h"

#include <stdlib.h>

#include "src/itx.h"
#include "src/levels.h"
#include "src/scan.h"
#include "src/tables.h"

/* By default the output of all functions, including the C code, is compared
 * to a model of the inverse transform process of the AV1 specification.
 *
 * Setting this to 0 compares the output to that of the C code instead, which
 * can be useful during development of new asm as it allows for (temporarily)
 * modifying the reference C code. The input coefficients are still guaranteed
 * to fulfill the requirements of bitstream conformance in either case. */
#ifndef ITX_SPEC_REFERENCE
#define ITX_SPEC_REFERENCE 1
#endif

enum Tx1D { DCT, ADST, FLIPADST, IDENTITY, WHT };

static const uint8_t itx_1d_types[N_TX_TYPES_PLUS_LL][2] = {
    [DCT_DCT]           = { DCT,      DCT      },
    [ADST_DCT]          = { DCT,      ADST     },
    [DCT_ADST]          = { ADST,     DCT      },
    [ADST_ADST]         = { ADST,     ADST     },
    [FLIPADST_DCT]      = { DCT,      FLIPADST },
    [DCT_FLIPADST]      = { FLIPADST, DCT      },
    [FLIPADST_FLIPADST] = { FLIPADST, FLIPADST },
    [ADST_FLIPADST]     = { FLIPADST, ADST     },
    [FLIPADST_ADST]     = { ADST,     FLIPADST },
    [IDTX]              = { IDENTITY, IDENTITY },
    [V_DCT]             = { IDENTITY, DCT      },
    [H_DCT]             = { DCT,      IDENTITY },
    [V_ADST]            = { IDENTITY, ADST     },
    [H_ADST]            = { ADST,     IDENTITY },
    [V_FLIPADST]        = { IDENTITY, FLIPADST },
    [H_FLIPADST]        = { FLIPADST, IDENTITY },
    [WHT_WHT]           = { WHT,      WHT      },
};

static const char *const itx_1d_names[5] = {
    [DCT]      = "dct",
    [ADST]     = "adst",
    [FLIPADST] = "flipadst",
    [IDENTITY] = "identity",
    [WHT]      = "wht"
};

/* Transform_Row_Shift[] from section 7.13.3 of the AV1 specification */
static const uint8_t row_shifts[N_RECT_TX_SIZES] = {
    [TX_4X4]    = 0, [TX_8X8]    = 1, [TX_16X16]  = 2, [TX_32X32]  = 2,
    [TX_64X64]  = 2, [RTX_4X8]   = 0, [RTX_8X4]   = 0, [RTX_8X16]  = 1,
    [RTX_16X8]  = 1, [RTX_16X32] = 1, [RTX_32X16] = 1, [RTX_32X64] = 1,
    [RTX_64X32] = 1, [RTX_4X16]  = 1, [RTX_16X4]  = 1, [RTX_8X32]  = 2,
    [RTX_32X8]  = 2, [RTX_16X64] = 2, [RTX_64X16] = 2,
};

/* The following is a straightforward (and slow) implementation of the inverse
 * transform process exactly as described in section 7.13 of the AV1
 * specification. It is used for determining whether or not a given set of
 * coefficients fulfills all the requirements of bitstream conformance, as
 * the behavior of optimized implementations is only well-defined for such
 * coefficients, and as the reference which all functions are tested against.
 *
 * Note that there is a difference between the two butterfly functions:
 * The output of B() is required to fit in r bits, whereas the output
 * of H() is clipped to r bits, i.e. the latter is allowed to overflow. */
typedef struct SpecItx {
    int32_t T[64];
    int min, max; /* range of a signed r-bit integer */
    int conformant;
} SpecItx;

static void spec_set_range(SpecItx *const s, const int r) {
    s->min = -(1 << (r - 1));
    s->max = (1 << (r - 1)) - 1;
}

static void spec_check(SpecItx *const s, const int64_t v, const int shift) {
    const int64_t lim = (int64_t)(s->max + 1) << shift;
    if (v < -lim || v >= lim)
        s->conformant = 0;
}

static int64_t round2(const int64_t x, const int n) {
    return n ? (x + ((int64_t)1 << (n - 1))) >> n : x;
}

static int brev(const int num_bits, const int x) {
    int t = 0;
    for (int i = 0; i < num_bits; i++)
        t += ((x >> i) & 1) << (num_bits - 1 - i);
    return t;
}

static int cos128(const int angle) {
    static const int16_t cos128_lookup[65] = {
        4096, 4095, 4091, 4085, 4076, 4065, 4052, 4036,
        4017, 3996, 3973, 3948, 3920, 3889, 3857, 3822,
        3784, 3745, 3703, 3659, 3612, 3564, 3513, 3461,
        3406, 3349, 3290, 3229, 3166, 3102, 3035, 2967,
        2896, 2824, 2751, 2675, 2598, 2520, 2440, 2359,
        2276, 2191, 2106, 2019, 1931, 1842, 1751, 1660,
        1567, 1474, 1380, 1285, 1189, 1092,  995,  897,
         799,  700,  601,  501,  401,  301,  201,  101, 0
    };
    const int angle2 = angle & 255;
    if (angle2 <=  64) return  cos128_lookup[angle2];
    if (angle2 <= 128) return -cos128_lookup[128 - angle2];
    if (angle2 <= 192) return -cos128_lookup[angle2 - 128];
    return cos128_lookup[256 - angle2];
}

static int sin128(const int angle) {
    return cos128(angle - 64);
}

static void spec_butterfly(SpecItx *const s, const int a, const int b,
                           const int angle, const int flip)
{
    const int64_t ta = s->T[a], tb = s->T[b];
    const int64_t x = round2(ta * cos128(angle) - tb * sin128(angle), 12);
    const int64_t y = round2(ta * sin128(angle) + tb * cos128(angle), 12);
    spec_check(s, x, 0);
    spec_check(s, y, 0);
    s->T[flip ? b : a] = (int32_t)x;
    s->T[flip ? a : b] = (int32_t)y;
}

static void spec_hadamard(SpecItx *const s, int a, int b, const int flip) {
    if (flip) { const int t = a; a = b; b = t; }
    const int x = s->T[a], y = s->T[b];
    s->T[a] = iclip(x + y, s->min, s->max);
    s->T[b] = iclip(x - y, s->min, s->max);
}

#define B(a, b, angle, flip) spec_butterfly(s, a, b, angle, flip)
#define H(a, b, flip) spec_hadamard(s, a, b, flip)
#define FOR(var, n) for (int var = 0; var < (n); var++)

/* 7.13.2.2 + 7.13.2.3 */
static void spec_idct(SpecItx *const s, const int n) {
    int32_t copy[64];
    memcpy(copy, s->T, sizeof(copy));
    FOR(i, 1 << n) s->T[i] = copy[brev(n, i)];

    if (n == 6) FOR(i, 16) B(32 + i, 63 - i, 63 - 4 * brev(4, i), 0);
    if (n >= 5) FOR(i,  8) B(16 + i, 31 - i, 6 + (brev(3, 7 - i) << 3), 0);
    if (n == 6) FOR(i, 16) H(32 + i * 2, 33 + i * 2, i & 1);
    if (n >= 4) FOR(i,  4) B(8 + i, 15 - i, 12 + (brev(2, 3 - i) << 4), 0);
    if (n >= 5) FOR(i,  8) H(16 + 2 * i, 17 + 2 * i, i & 1);
    if (n == 6) FOR(i,  4) FOR(j, 2) B(62 - i * 4 - j, 33 + i * 4 + j,
                                       60 - 16 * brev(2, i) + 64 * j, 1);
    if (n >= 3) FOR(i,  2) B(4 + i, 7 - i, 56 - 32 * i, 0);
    if (n >= 4) FOR(i,  4) H(8 + 2 * i, 9 + 2 * i, i & 1);
    if (n >= 5) FOR(i,  2) FOR(j, 2) B(30 - 4 * i - j, 17 + 4 * i + j,
                                       24 + (j << 6) + ((1 - i) << 5), 1);
    if (n == 6) FOR(i,  8) FOR(j, 2) H(32 + i * 4 + j, 35 + i * 4 - j, i & 1);
    /*n >= 2*/  FOR(i,  2) B(2 * i, 2 * i + 1, 32 + 16 * i, 1 - i);
    if (n >= 3) FOR(i,  2) H(4 + 2 * i, 5 + 2 * i, i);
    if (n >= 4) FOR(i,  2) B(14 - i, 9 + i, 48 + 64 * i, 1);
    if (n >= 5) FOR(i,  4) FOR(j, 2) H(16 + 4 * i + j, 19 + 4 * i - j, i & 1);
    if (n == 6) FOR(i,  2) FOR(j, 4) B(61 - i * 8 - j, 34 + i * 8 + j,
                                       56 - i * 32 + (j >> 1) * 64, 1);
    /*n >= 2*/  FOR(i,  2) H(i, 3 - i, 0);
    if (n >= 3)            B(6, 5, 32, 1);
    if (n >= 4) FOR(i,  2) FOR(j, 2) H(8 + 4 * i + j, 11 + 4 * i - j, i);
    if (n >= 5) FOR(i,  4) B(29 - i, 18 + i, 48 + (i >> 1) * 64, 1);
    if (n == 6) FOR(i,  4) FOR(j, 4) H(32 + 8 * i + j, 39 + 8 * i - j, i & 1);
    if (n >= 3) FOR(i,  4) H(i, 7 - i, 0);
    if (n >= 4) FOR(i,  2) B(13 - i, 10 + i, 32, 1);
    if (n >= 5) FOR(i,  2) FOR(j, 4) H(16 + i * 8 + j, 23 + i * 8 - j, i);
    if (n == 6) FOR(i,  8) B(59 - i, 36 + i, i < 4 ? 48 : 112, 1);
    if (n >= 4) FOR(i,  8) H(i, 15 - i, 0);
    if (n >= 5) FOR(i,  4) B(27 - i, 20 + i, 32, 1);
    if (n == 6) FOR(i,  8) { H(32 + i, 47 - i, 0); H(48 + i, 63 - i, 1); }
    if (n >= 5) FOR(i, 16) H(i, 31 - i, 0);
    if (n == 6) FOR(i,  8) B(55 - i, 40 + i, 32, 1);
    if (n == 6) FOR(i, 32) H(i, 63 - i, 0);
}

/* 7.13.2.4 */
static void spec_iadst_in_perm(SpecItx *const s, const int n) {
    const int n0 = 1 << n;
    int32_t copy[16];
    memcpy(copy, s->T, sizeof(copy));
    FOR(i, n0) s->T[i] = copy[(i & 1) ? i - 1 : n0 - i - 1];
}

/* 7.13.2.5 */
static void spec_iadst_out_perm(SpecItx *const s, const int n) {
    int32_t copy[16];
    memcpy(copy, s->T, sizeof(copy));
    FOR(i, 1 << n) {
        const int a = (i >> 3) & 1;
        const int b = ((i >> 2) & 1) ^ ((i >> 3) & 1);
        const int c = ((i >> 1) & 1) ^ ((i >> 2) & 1);
        const int d = (i & 1) ^ ((i >> 1) & 1);
        const int idx = ((d << 3) | (c << 2) | (b << 1) | a) >> (4 - n);
        s->T[i] = (i & 1) ? -copy[idx] : copy[idx];
    }
}

/* 7.13.2.6 */
static void spec_iadst4(SpecItx *const s) {
    enum { SINPI_1_9 = 1321, SINPI_2_9 = 2482, SINPI_3_9 = 3344, SINPI_4_9 = 3803 };
    int32_t *const T = s->T;
    int64_t t[7], x[4];
#define SET(dst, val, shift) spec_check(s, dst = (val), shift)
    SET(t[0], (int64_t)SINPI_1_9 * T[0], 12);
    SET(t[1], (int64_t)SINPI_2_9 * T[0], 12);
    SET(t[2], (int64_t)SINPI_3_9 * T[1], 12);
    SET(t[3], (int64_t)SINPI_4_9 * T[2], 12);
    SET(t[4], (int64_t)SINPI_1_9 * T[2], 12);
    SET(t[5], (int64_t)SINPI_2_9 * T[3], 12);
    SET(t[6], (int64_t)SINPI_4_9 * T[3], 12);
    int64_t a7, b7;
    SET(a7, (int64_t)T[0] - T[2], 1);
    SET(b7, a7 + T[3], 0);

    SET(t[0], t[0] + t[3], 12);
    SET(t[1], t[1] - t[4], 12);
    t[3] = t[2];
    SET(t[2], SINPI_3_9 * b7, 12);

    SET(t[0], t[0] + t[5], 12);
    SET(t[1], t[1] - t[6], 12);

    SET(x[0], t[0] + t[3], 12);
    SET(x[1], t[1] + t[3], 12);
    x[2] = t[2];
    SET(x[3], t[0] + t[1], 12);

    SET(x[3], x[3] - t[3], 12);
#undef SET

    FOR(i, 4) T[i] = (int32_t)round2(x[i], 12);
}

/* 7.13.2.7 */
static void spec_iadst8(SpecItx *const s) {
    spec_iadst_in_perm(s, 3);
    FOR(i, 4) B(2 * i, 2 * i + 1, 60 - 16 * i, 1);
    FOR(i, 4) H(i, 4 + i, 0);
    FOR(i, 2) B(4 + 3 * i, 5 + i, 48 - 32 * i, 1);
    FOR(i, 2) FOR(j, 2) H(4 * j + i, 2 + 4 * j + i, 0);
    FOR(i, 2) B(2 + 4 * i, 3 + 4 * i, 32, 1);
    spec_iadst_out_perm(s, 3);
}

/* 7.13.2.8 */
static void spec_iadst16(SpecItx *const s) {
    spec_iadst_in_perm(s, 4);
    FOR(i, 8) B(2 * i, 2 * i + 1, 62 - 8 * i, 1);
    FOR(i, 8) H(i, 8 + i, 0);
    FOR(i, 2) {
        B( 8 + 2 * i,  9 + 2 * i, 56 - 32 * i, 1);
        B(13 + 2 * i, 12 + 2 * i,  8 + 32 * i, 1);
    }
    FOR(i, 4) FOR(j, 2) H(8 * j + i, 4 + 8 * j + i, 0);
    FOR(i, 2) FOR(j, 2) B(4 + 8 * j + 3 * i, 5 + 8 * j + i, 48 - 32 * i, 1);
    FOR(i, 2) FOR(j, 4) H(4 * j + i, 2 + 4 * j + i, 0);
    FOR(i, 4) B(2 + 4 * i, 3 + 4 * i, 32, 1);
    spec_iadst_out_perm(s, 4);
}

#undef B
#undef H

/* 7.13.2.10 */
static void spec_iwht(SpecItx *const s, const int shift) {
    int32_t *const T = s->T;
    int a = T[0] >> shift;
    int c = T[1] >> shift;
    int d = T[2] >> shift;
    int b = T[3] >> shift;
    a += c;
    d -= b;
    const int e = (a - d) >> 1;
    b = e - b;
    c = e - c;
    a -= b;
    d += c;
    T[0] = a;
    T[1] = b;
    T[2] = c;
    T[3] = d;
}

/* 7.13.2.11 - 7.13.2.15 */
static void spec_iidentity(SpecItx *const s, const int n) {
    FOR(i, 1 << n) {
        const int64_t in = s->T[i];
        s->T[i] = (int32_t)(n == 2 ? round2(in *  5793, 12) :
                            n == 3 ? in * 2 :
                            n == 4 ? round2(in * 11586, 12) :
                                     in * 4);
    }
}

static void spec_itx_1d(SpecItx *const s, const enum Tx1D type, const int n,
                        const int wht_shift)
{
    switch (type) {
    case DCT:
        spec_idct(s, n);
        break;
    case ADST:
    case FLIPADST:
        if (n == 2)
            spec_iadst4(s);
        else if (n == 3)
            spec_iadst8(s);
        else
            spec_iadst16(s);
        break;
    case IDENTITY:
        spec_iidentity(s, n);
        break;
    case WHT:
        spec_iwht(s, wht_shift);
        break;
    }
}

/* 7.13.3. Calculates the residual (in raster scan order with a stride of
 * w, prior to flipping) and returns whether or not the coefficients
 * conform to the requirements of the specification. */
static int spec_inv_txfm(int32_t *const residual, const coef *const coeff,
                         const enum RectTxfmSize tx, const enum TxfmType txtp,
                         const int bpc)
{
    const TxfmInfo *const t_dim = &dav1d_txfm_dimensions[tx];
    const int log2w = t_dim->lw + 2, log2h = t_dim->lh + 2;
    const int w = 1 << log2w, h = 1 << log2h;
    const int sw = imin(w, 32), sh = imin(h, 32);
    const int lossless = txtp == WHT_WHT;
    const int row_shift = lossless ? 0 : row_shifts[tx];
    const int col_shift = lossless ? 0 : 4;
    const int is_rect2 = abs(log2w - log2h) == 1;
    SpecItx s;
    s.conformant = 1;

    /* 7.12.3: Dequantized coefficients are clipped to 8 + BitDepth bits */
    spec_set_range(&s, 8 + bpc);
    FOR(i, sw * sh) spec_check(&s, coeff[i], 0);

    FOR(i, h) {
        int nonzero = 0;
        FOR(j, w) {
            s.T[j] = i < sh && j < sw ? coeff[j * sh + i] : 0;
            if (is_rect2)
                s.T[j] = (int32_t)round2((int64_t)s.T[j] * 2896, 12);
            nonzero |= s.T[j];
        }
        /* Skip the transform if the output is known to be all-zero */
        if (nonzero)
            spec_itx_1d(&s, itx_1d_types[txtp][0], log2w, 2);
        FOR(j, w) residual[i * w + j] = (int32_t)round2(s.T[j], row_shift);
    }

    /* 7.12.3: The residual has to fit in 1 + BitDepth bits when lossless */
    if (lossless) {
        spec_set_range(&s, 1 + bpc);
        FOR(i, w * h) spec_check(&s, residual[i], 0);
    }

    spec_set_range(&s, imax(bpc + 6, 16));
    FOR(i, w * h) residual[i] = iclip(residual[i], s.min, s.max);

    FOR(j, w) {
        int nonzero = 0;
        FOR(i, h) nonzero |= s.T[i] = residual[i * w + j];
        if (nonzero)
            spec_itx_1d(&s, itx_1d_types[txtp][1], log2h, 0);
        FOR(i, h) residual[i * w + j] = (int32_t)round2(s.T[i], col_shift);
    }

    if (lossless) {
        spec_set_range(&s, 1 + bpc);
        FOR(i, w * h) spec_check(&s, residual[i], 0);
    }

    return s.conformant;
}

#undef FOR

static int rnd_coef(const int coef_max) {
    return (int)(rnd() & (2 * coef_max + 1)) - coef_max - 1;
}

static int rnd_extreme_coef(const int coef_max) {
    switch (rnd() & 3) {
    case 0:  return -coef_max - 1;
    case 1:  return coef_max;
    case 2:  return rnd_coef(coef_max);
    default: return rnd_coef(coef_max) >> (rnd() % 12); /* random magnitude */
    }
}

/* Lossless coefficients are multiples of 4, as dc_q(0) == ac_q(0) == 4 */
static int round_coef(const int c, const enum TxfmType txtp) {
    return txtp == WHT_WHT ? c - c % 4 : c;
}

enum CoefMode {
    COEF_SPARSE,   /* a limited number of mostly large coefficients */
    COEF_DENSE,    /* random coefficients everywhere, as large as possible */
    N_COEF_MODES
};

static int apply_random_eob(coef *coeff, const enum RectTxfmSize tx,
                            const enum TxfmType txtp, const int sw, const int sh,
                            const int subsh, int *const max_eob)
{
    /* Pick a random eob (the scan order index of the last coefficient which
     * is allowed to be non-zero) such that only the topleft $sub out of $sz
     * (where $sz >= $sub) coefficients in both dimensions can be non-zero,
     * and zero all coefficients located after it. This leads to branching to
     * specific optimized simd versions (e.g. dc-only) so that we get full asm
     * coverage in this test. The largest eob which results in the same
     * branches being taken is stored in max_eob for use in benchmarks.
     *
     * The unused part of the coefficient buffer is filled with random data. */

    const enum TxClass tx_class = dav1d_tx_type_class[txtp];
    const uint16_t *const scan = dav1d_scans[tx];
    const int sub_high = subsh > 0 ? subsh * 8 - 1 : 0;
    const int sub_low  = subsh > 1 ? sub_high - 8 : 0;
    int n, eob;

    for (n = 0, eob = 0; n < sw * sh; n++) {
        int rc, rcx, rcy;
        if (tx_class == TX_CLASS_2D)
            rc = scan[n], rcx = rc % sh, rcy = rc / sh;
        else if (tx_class == TX_CLASS_H)
            rcx = n % sh, rcy = n / sh, rc = n;
        else /* tx_class == TX_CLASS_V */
            rcx = n / sw, rcy = n % sw, rc = rcy * sh + rcx;

        /* Pick a random eob within this sub-itx */
        if (rcx > sub_high || rcy > sub_high) {
            break; /* upper boundary */
        } else if (!eob && (rcx > sub_low || rcy > sub_low))
            eob = n; /* lower boundary */
    }
    *max_eob = n - 1;

    if (eob)
        eob += rnd() % (n - eob);
    if (tx_class == TX_CLASS_2D)
        for (n = eob + 1; n < sw * sh; n++)
            coeff[scan[n]] = 0;
    else if (tx_class == TX_CLASS_H)
        for (n = eob + 1; n < sw * sh; n++)
            coeff[n] = 0;
    else /* tx_class == TX_CLASS_V */ {
        for (int rcx = eob / sw, rcy = eob % sw; rcx < sh; rcx++, rcy = -1)
            while (++rcy < sw)
                coeff[rcy * sh + rcx] = 0;
        n = sw * sh;
    }
    for (; n < 32 * 32; n++)
        coeff[n] = rnd();
    return eob;
}

/* Scales down the coefficients until they fulfill all the requirements of
 * bitstream conformance. This intentionally ends up close to the limit of
 * what's allowed in order to stress the handling of large intermediates. */
static void fit_coefs(coef *const coeff, int32_t *const residual,
                      const enum RectTxfmSize tx, const enum TxfmType txtp,
                      const int n, const int bpc)
{
    int32_t orig[32 * 32];

    if (spec_inv_txfm(residual, coeff, tx, txtp, bpc))
        return;

    /* Find the largest scaling factor which results in valid coefficients */
    for (int i = 0; i < n; i++)
        orig[i] = coeff[i];
    for (int scale = 0, step = 128;; step >>= 1) {
        const int s = scale + step;
        for (int i = 0; i < n; i++)
            coeff[i] = round_coef(orig[i] * s / 256, txtp);
        if (spec_inv_txfm(residual, coeff, tx, txtp, bpc)) {
            scale = s;
            if (!step)
                return;
        }
    }
}

/* residual is only used as a scratch buffer */
static int gen_coefs(coef *const coeff, int32_t *const residual,
                     const enum RectTxfmSize tx, const enum TxfmType txtp,
                     const int w, const int h, const int subsh,
                     int *const max_eob, const int bpc,
                     const enum CoefMode mode)
{
    const int sw = imin(w, 32), sh = imin(h, 32), n = sw * sh;
    /* 7.12.3: Dequantized coefficients are clipped to 8 + BitDepth bits.
     * Lossless residuals are far more restricted than that however. */
    const int coef_max = (1 << (txtp == WHT_WHT ? 3 + bpc : 7 + bpc)) - 1;
    uint16_t idx[32 * 32];
    int num_idx = 0;

    /* Determine which coefficients are allowed to be non-zero */
    for (int i = 0; i < n; i++)
        coeff[i] = 1;
    const int eob = apply_random_eob(coeff, tx, txtp, sw, sh, subsh, max_eob);
    for (int i = 0; i < n; i++)
        if (coeff[i])
            idx[num_idx++] = i;

    const enum TxClass tx_class = dav1d_tx_type_class[txtp];
    const int eob_rc = tx_class == TX_CLASS_2D ? dav1d_scans[tx][eob] :
                       tx_class == TX_CLASS_H  ? eob :
                                                 (eob % sw) * sh + eob / sw;

    if (mode == COEF_SPARSE) {
        /* Insert coefficients one at a time for as long as the result is
         * valid. Unlike scaling this retains the exact (extreme) values.
         * Start with the last coefficient, as that one is always non-zero
         * in real bitstreams. */
        memset(coeff, 0, n * sizeof(*coeff));
        for (int i = 0; i < 16; i++) {
            const int rc = i ? idx[rnd() % num_idx] : eob_rc;
            const coef prev = coeff[rc];
            coeff[rc] = round_coef(rnd_extreme_coef(coef_max), txtp);
            if (!spec_inv_txfm(residual, coeff, tx, txtp, bpc))
                coeff[rc] = prev;
        }
    } else {
        for (int i = 0; i < num_idx; i++)
            coeff[idx[i]] = round_coef(rnd_coef(coef_max), txtp);
        fit_coefs(coeff, residual, tx, txtp, n, bpc);
    }

    /* The code paths selected by the eob are only fully exercised if at least
     * one of the coefficients which are located outside of the area covered
     * by the previous subsh is non-zero, so make sure that's always the case. */
    const int sub_low = subsh > 1 ? subsh * 8 - 9 : 0;
#define IN_SUBSH(rc) (!subsh || (rc) % sh > sub_low || (rc) / sh > sub_low)
    int nonzero = 0;
    for (int i = 0; i < num_idx; i++)
        if (IN_SUBSH(idx[i]))
            nonzero |= coeff[idx[i]];
    if (!nonzero) {
        int rc = eob_rc;
        while (!IN_SUBSH(rc))
            rc = idx[rnd() % num_idx];
        for (int c = rnd() & 1 ? coef_max : -coef_max - 1;; c /= 2) {
            coeff[rc] = round_coef(c, txtp);
            if (!coeff[rc]) {
                /* A single small coefficient is always valid by itself */
                memset(coeff, 0, n * sizeof(*coeff));
                coeff[rc] = 4;
                break;
            }
            if (spec_inv_txfm(residual, coeff, tx, txtp, bpc))
                break;
        }
    }
#undef IN_SUBSH

    return eob;
}

static void check_itxfm_add(Dav1dInvTxfmDSPContext *const c,
                            const enum RectTxfmSize tx)
{
    ALIGN_STK_64(coef, coeff, 2, [32 * 32]);
    PIXEL_RECT(c_dst, 64, 64);
    PIXEL_RECT(a_dst, 64, 64);
    int32_t residual[64 * 64];

    static const uint8_t subsh_iters[5] = { 2, 2, 3, 5, 5 };

    const int w = dav1d_txfm_dimensions[tx].w * 4;
    const int h = dav1d_txfm_dimensions[tx].h * 4;
    const int subsh_max = subsh_iters[imax(dav1d_txfm_dimensions[tx].lw,
                                           dav1d_txfm_dimensions[tx].lh)];
#if BITDEPTH == 16
    const int bpc_min = 10, bpc_max = 12;
#else
    const int bpc_min = 8, bpc_max = 8;
#endif

    declare_func(void, pixel *dst, ptrdiff_t dst_stride, coef *coeff,
                 int eob HIGHBD_DECL_SUFFIX);

    for (int bpc = bpc_min; bpc <= bpc_max; bpc += 2) {
        bitfn(dav1d_itx_dsp_init)(c, bpc);
        for (enum TxfmType txtp = 0; txtp < N_TX_TYPES_PLUS_LL; txtp++)
            for (int subsh = !!txtp; subsh < subsh_max; subsh++)
                if (check_func(c->itxfm_add[tx][txtp],
                               "inv_txfm_add_%dx%d_%s_%s_%d_%dbpc",
                               w, h, itx_1d_names[itx_1d_types[txtp][0]],
                               itx_1d_names[itx_1d_types[txtp][1]], subsh,
                               bpc))
                {
                    const int bitdepth_max = (1 << bpc) - 1;
#if ITX_SPEC_REFERENCE
                    const int flip_x = itx_1d_types[txtp][0] == FLIPADST;
                    const int flip_y = itx_1d_types[txtp][1] == FLIPADST;
#endif
                    int max_eob;

                    for (enum CoefMode mode = 0; mode < N_COEF_MODES; mode++) {
                        const int eob = gen_coefs(coeff[0], residual, tx, txtp,
                                                  w, h, subsh, &max_eob, bpc,
                                                  mode);
                        memcpy(coeff[1], coeff[0], sizeof(*coeff));

                        CLEAR_PIXEL_RECT(c_dst);
                        CLEAR_PIXEL_RECT(a_dst);

                        for (int y = 0; y < h; y++)
                            for (int x = 0; x < w; x++)
                                c_dst[y*PXSTRIDE(c_dst_stride) + x] =
                                a_dst[y*PXSTRIDE(a_dst_stride) + x] = rnd() & bitdepth_max;

#if ITX_SPEC_REFERENCE
                        const int conformant =
                            spec_inv_txfm(residual, coeff[0], tx, txtp, bpc);
                        assert(conformant); /* guaranteed by gen_coefs() */
                        (void)conformant;
                        for (int y = 0; y < h; y++)
                            for (int x = 0; x < w; x++) {
                                const int xx = flip_x ? w - 1 - x : x;
                                const int yy = flip_y ? h - 1 - y : y;
                                pixel *const px = &c_dst[yy*PXSTRIDE(c_dst_stride) + xx];
                                *px = iclip_pixel(*px + residual[y * w + x]);
                            }
                        /* The coefficients are expected to be zeroed */
                        memset(coeff[0], 0, imin(w, 32) * imin(h, 32) * sizeof(coef));
#else
                        call_ref(c_dst, c_dst_stride, coeff[0], eob
                                 HIGHBD_TAIL_SUFFIX);
#endif

                        call_new(a_dst, a_dst_stride, coeff[1], eob
                                 HIGHBD_TAIL_SUFFIX);

                        checkasm_check_pixel_padded(c_dst, c_dst_stride,
                                                    a_dst, a_dst_stride,
                                                    w, h, "dst");
                        if (memcmp(coeff[0], coeff[1], sizeof(*coeff)))
                            fail();
                    }

                    bench_new(alternate(c_dst, a_dst), a_dst_stride,
                              alternate(coeff[0], coeff[1]), max_eob HIGHBD_TAIL_SUFFIX);
                }
    }
}

void bitfn(checkasm_check_itx)(void) {
    static const uint8_t txfm_size_order[N_RECT_TX_SIZES] = {
        TX_4X4,                                               // tx4
        RTX_4X8,   RTX_8X4,   TX_8X8,                         // tx8
        RTX_4X16,  RTX_16X4,  RTX_8X16,  RTX_16X8,  TX_16X16, // tx16
        RTX_8X32,  RTX_32X8,  RTX_16X32, RTX_32X16, TX_32X32, // tx32
        RTX_16X64, RTX_64X16, RTX_32X64, RTX_64X32, TX_64X64, // tx64
    };

    /* Zero unused function pointer elements. */
    Dav1dInvTxfmDSPContext c = { { { 0 } } };

    int idx = 0, tx;
    do {
        do {
            tx = txfm_size_order[idx++];
            check_itxfm_add(&c, tx);
        } while (tx >= N_TX_SIZES);
        report("add_tx%d", 4 << tx);
    } while (tx < N_TX_SIZES - 1);
    assert(idx == N_RECT_TX_SIZES);
}
