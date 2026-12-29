#if 1
#include "lf_mask_sumatra.h"
#else
/*
 * Copyright © 2026, VideoLAN and dav1d authors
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

#ifndef DAV1D_SRC_X86_LF_MASK_H
#define DAV1D_SRC_X86_LF_MASK_H

#include "src/cpu.h"

#if ARCH_X86_64
void dav1d_fill_levelcache_block_sse2(uint8_t (*level_cache_ptr)[2], ptrdiff_t b_stride,
                                      int bw, int bh, unsigned v0, unsigned v1);
void dav1d_fill_levelcache_block_avx2(uint8_t (*level_cache_ptr)[2], ptrdiff_t b_stride,
                                      int bw, int bh, unsigned v0, unsigned v1);
decl_mask_edges_inter_outer_fn(dav1d_mask_edges_inter_outer_sse2);
decl_mask_edges_inter_outer_fn(dav1d_mask_edges_inter_outer_avx2);

static ALWAYS_INLINE void lf_mask_dsp_init_x86(Dav1dLfMaskDSPContext *const s) {
    const unsigned flags = dav1d_get_cpu_flags();

    if (!(flags & DAV1D_X86_CPU_FLAG_SSE2)) return;
    s->fill_levelcache_block = dav1d_fill_levelcache_block_sse2;
    s->mask_edges_inter_outer = dav1d_mask_edges_inter_outer_sse2;

    if (!(flags & DAV1D_X86_CPU_FLAG_AVX2)) return;
    s->fill_levelcache_block = dav1d_fill_levelcache_block_avx2;
    s->mask_edges_inter_outer = dav1d_mask_edges_inter_outer_avx2;
}
#endif

#endif /* DAV1D_SRC_X86_LF_MASK_H */
#endif
