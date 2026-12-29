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

#include "config.h"

#include "common/frame.h"

#include "src/thread_task.h"
#include "src/fg_apply.h"

// Delayed resets identify frames by a 31-bit decode order sequence number,
// UINT_MAX meaning none. seq_dist(a, b) counts how many frames a comes after
// b: frames in flight are only a few apart, so 2^30 or more means that a is
// older.
static inline unsigned seq_dist(const unsigned a, const unsigned b) {
    return (a - b) & 0x7fffffff;
}

// This function resets the cur pointer to the first frame theoretically
// executable after a task completed (ie. each time we update some progress or
// insert some tasks in the queue).
// When f is set, it can be either from a completed task, or from tasks
// inserted in the queue, in which case we have to make sure the cur pointer
// isn't past this insert.
// The special case where f is NULL is to handle the reset after
// completing a task and locklessly signaling progress. In this case we don't
// enter a critical section, which is needed for this function, so we set an
// atomic for a delayed handling, happening here. Meaning we can call this
// function without any actual update other than what's in the atomic, hence
// this special case.
static inline int reset_task_cur(const Dav1dContext *const c,
                                 struct TaskThreadData *const ttd,
                                 const Dav1dFrameContext *const f)
{
    unsigned frame_idx = f ? (unsigned)(f - c->fc) : UINT_MAX;
    const unsigned first = ttd->first;
    const unsigned reset_seq = atomic_exchange_explicit(&ttd->reset_task_cur, UINT_MAX,
                                                        memory_order_acquire);
    unsigned reset_frame_idx = UINT_MAX;
    if (reset_seq != UINT_MAX) {
        // If that frame is done by now, dropping its reset would also drop
        // the resets of newer frames it replaced, so reset from first instead.
        const unsigned rel = seq_dist(reset_seq, ttd->first_seq);
        reset_frame_idx = first + (rel < 0x40000000U ? rel : 0);
        assert(reset_frame_idx - first < c->n_fc);
    }
    if (!ttd->cur && c->fc[first].task_thread.task_cur_prev == NULL)
        return 0;
    if (reset_frame_idx != UINT_MAX) {
        if (frame_idx == UINT_MAX) {
            if (reset_frame_idx > first + ttd->cur)
                return 0;
            ttd->cur = reset_frame_idx - first;
            goto cur_found;
        }
    } else if (frame_idx == UINT_MAX)
        return 0;
    if (frame_idx < first) frame_idx += c->n_fc;
    const unsigned min_frame_idx = umin(reset_frame_idx, frame_idx);
    const unsigned cur_frame_idx = first + ttd->cur;
    if (ttd->cur < c->n_fc && cur_frame_idx < min_frame_idx)
        return 0;
    for (ttd->cur = min_frame_idx - first; ttd->cur < c->n_fc; ttd->cur++)
        if (c->fc[(first + ttd->cur) % c->n_fc].task_thread.taskq)
            break;
cur_found:
    for (unsigned i = ttd->cur; i < c->n_fc; i++)
        c->fc[(first + i) % c->n_fc].task_thread.task_cur_prev = NULL;
    return 1;
}

static inline void reset_task_cur_async(struct TaskThreadData *const ttd,
                                        const Dav1dFrameContext *const f)
{
    unsigned seq = f->task_thread.seq;
    for (;;) {
        const unsigned last_seq =
            atomic_exchange_explicit(&ttd->reset_task_cur, seq, memory_order_release);
        if (last_seq == UINT_MAX || seq_dist(last_seq, seq) < 0x40000000U)
            break;
        // an older frame was pending a reset, put it back
        seq = last_seq;
    }
}

static void insert_task(Dav1dFrameContext *const f, Dav1dTask *const t) {
    if (atomic_load_explicit(f->c->flush, memory_order_relaxed)) return;
    // insert task back into task queue
    Dav1dTask *t_ptr, *prev_t = NULL;
    for (t_ptr = f->task_thread.taskq;
         t_ptr; prev_t = t_ptr, t_ptr = t_ptr->next)
    {
        // entropy coding precedes other steps
        if (t_ptr->type == DAV1D_TASK_TYPE_TILE_ENTROPY) {
            if (t->type > DAV1D_TASK_TYPE_TILE_ENTROPY) continue;
            // both are entropy
            if (t->sby > t_ptr->sby) continue;
            if (t->sby < t_ptr->sby) break;
            // same sby
        } else {
            if (t->type == DAV1D_TASK_TYPE_TILE_ENTROPY) break;
            if (t->sby > t_ptr->sby) continue;
            if (t->sby < t_ptr->sby) break;
            // same sby
            if (t->type > t_ptr->type) continue;
            if (t->type < t_ptr->type) break;
            // same task type
        }

        // sort by tile-id
        assert(t->type == DAV1D_TASK_TYPE_TILE_RECONSTRUCTION ||
               t->type == DAV1D_TASK_TYPE_TILE_ENTROPY);
        assert(t->type == t_ptr->type);
        assert(t_ptr->sby == t->sby);
        const int p = t->type == DAV1D_TASK_TYPE_TILE_ENTROPY;
        const int t_tile_idx = (int) (t - f->task_thread.tile_tasks[p]);
        const int p_tile_idx = (int) (t_ptr - f->task_thread.tile_tasks[p]);
        assert(t_tile_idx != p_tile_idx);
        if (t_tile_idx < p_tile_idx) break;
    }
    if (prev_t) prev_t->next = t;
    else f->task_thread.taskq = t;
    t->next = t_ptr;
    reset_task_cur(f->c, f->task_thread.ttd, f);
}

static inline void add_pending(Dav1dFrameContext *const f,
                               Dav1dTask *const first, Dav1dTask *const last)
{
    uintptr_t head = atomic_load_explicit(&f->task_thread.pending_tasks,
                                          memory_order_relaxed);
    do {
        last->next = (Dav1dTask *) head;
    } while (!atomic_compare_exchange_weak_explicit(&f->task_thread.pending_tasks,
                                                    &head, (uintptr_t) first,
                                                    memory_order_release,
                                                    memory_order_relaxed));
}

static inline int merge_pending_frame(Dav1dFrameContext *const f) {
    if (!atomic_load_explicit(&f->task_thread.pending_tasks, memory_order_relaxed)) return 0;
    Dav1dTask *t = (Dav1dTask *) atomic_exchange_explicit(&f->task_thread.pending_tasks, 0,
                                                          memory_order_acquire);
    while (t) {
        Dav1dTask *const tmp = t->next;
        insert_task(f, t);
        t = tmp;
    }
    return 1;
}

static inline int merge_pending(const Dav1dContext *const c) {
    int res = 0;
    for (unsigned i = 0; i < c->n_fc; i++)
        res |= merge_pending_frame(&c->fc[i]);
    return res;
}

static int create_filter_sbrow(Dav1dFrameContext *const f,
                               const int pass, Dav1dTask **res_t)
{
    const int has_deblock = f->frame_hdr->loopfilter.level_y[0] ||
                            f->frame_hdr->loopfilter.level_y[1];
    const int has_cdef = f->lf.cdef_planes;
    const int has_resize = f->frame_hdr->width[0] != f->frame_hdr->width[1];
    const int has_lr = f->lf.restore_planes;

    Dav1dTask *tasks = f->task_thread.tasks;
    const int uses_2pass = f->c->n_fc > 1;
    int num_tasks = f->sbh * (1 + uses_2pass);
    if (num_tasks > f->task_thread.num_tasks) {
        const size_t size = sizeof(Dav1dTask) * num_tasks;
        tasks = dav1d_realloc(ALLOC_COMMON_CTX, f->task_thread.tasks, size);
        if (!tasks) return DAV1D_ERR(ENOMEM);
        memset(tasks, 0, size);
        f->task_thread.tasks = tasks;
        f->task_thread.num_tasks = num_tasks;
    }
    tasks += f->sbh * (pass & 1);

    if (pass & 1) {
        atomic_store_explicit(&f->frame_thread.entropy_progress, 0, memory_order_relaxed);
    } else {
        const int prog_sz = ((f->sbh + 31) & ~31) >> 5;
        if (prog_sz > f->frame_thread.prog_sz) {
            atomic_uint *const prog = dav1d_realloc(ALLOC_COMMON_CTX, f->frame_thread.frame_progress,
                                                    2 * prog_sz * sizeof(*prog));
            if (!prog) return DAV1D_ERR(ENOMEM);
            f->frame_thread.frame_progress = prog;
            f->frame_thread.copy_lpf_progress = prog + prog_sz;
        }
        f->frame_thread.prog_sz = prog_sz;
        memset(f->frame_thread.frame_progress, 0, prog_sz * sizeof(atomic_uint));
        memset(f->frame_thread.copy_lpf_progress, 0, prog_sz * sizeof(atomic_uint));
        atomic_store_explicit(&f->frame_thread.deblock_progress, 0, memory_order_relaxed);
    }
    f->frame_thread.next_tile_row[pass & 1] = 0;

    Dav1dTask *t = &tasks[0];
    t->sby = 0;
    t->recon_progress = 1;
    t->deblock_progress = 0;
    t->type = pass == 1 ? DAV1D_TASK_TYPE_ENTROPY_PROGRESS :
              has_deblock ? DAV1D_TASK_TYPE_DEBLOCK_COLS :
              has_cdef || has_lr /* i.e. LR backup */ ? DAV1D_TASK_TYPE_DEBLOCK_ROWS :
              has_resize ? DAV1D_TASK_TYPE_SUPER_RESOLUTION :
              DAV1D_TASK_TYPE_RECONSTRUCTION_PROGRESS;

    *res_t = t;
    return 0;
}

int dav1d_task_create_tile_sbrow(Dav1dFrameContext *const f, const int pass,
                                 const int cond_signal)
{
    Dav1dTask *tasks = f->task_thread.tile_tasks[0];
    const int uses_2pass = f->c->n_fc > 1;
    const int n_tasks_per_pass = f->frame_hdr->tiling.cols * f->frame_hdr->tiling.rows;
    const int n_tasks = n_tasks_per_pass * (1 + uses_2pass);
    if (pass < 2) {
        if (n_tasks > f->task_thread.num_tile_tasks) {
            const size_t size = sizeof(Dav1dTask) * n_tasks;
            tasks = dav1d_realloc(ALLOC_COMMON_CTX, f->task_thread.tile_tasks[0], size);
            if (!tasks) return DAV1D_ERR(ENOMEM);
            memset(tasks, 0, size);
            f->task_thread.tile_tasks[0] = tasks;
            f->task_thread.num_tile_tasks = n_tasks;
        }
        f->task_thread.tile_tasks[1] = tasks + n_tasks_per_pass;
    }
    assert(n_tasks <= f->task_thread.num_tile_tasks);

    Dav1dTask *pf_t;
    const int res = create_filter_sbrow(f, pass, &pf_t);
    if (res) return res;

    Dav1dTask *const p1_tasks = f->task_thread.tile_tasks[1];
    Dav1dTask *prev_t = NULL;
    if (pass == 2) {
        prev_t = &p1_tasks[n_tasks_per_pass - 1];
        // PF task is scheduled after the last sby=0 TILE task
        if (f->frame_hdr->tiling.rows == 1)
            prev_t = prev_t->next;
    }
    tasks += (pass & 1) * n_tasks_per_pass;
    for (int tile_idx = 0; tile_idx < n_tasks_per_pass; tile_idx++) {
        Dav1dTileState *const ts = &f->ts[tile_idx];
        Dav1dTask *t = &tasks[tile_idx];
        t->sby = ts->tiling.row_start >> f->sb_shift;
        if (pf_t && t->sby) {
            prev_t->next = pf_t;
            prev_t = pf_t;
            pf_t = NULL;
        }
        t->recon_progress = 0;
        t->deblock_progress = 0;
        t->deps_skip = 0;
        t->type = pass != 1 ? DAV1D_TASK_TYPE_TILE_RECONSTRUCTION :
                              DAV1D_TASK_TYPE_TILE_ENTROPY;
        if (prev_t) prev_t->next = t;
        prev_t = t;
    }
    if (pf_t) {
        prev_t->next = pf_t;
        prev_t = pf_t;
    }

    f->task_thread.done[pass & 1] = 0;

    if (!(pass & 1)) {
        atomic_store_explicit(&f->task_thread.init_done, 1, memory_order_relaxed);
        add_pending(f, f->task_thread.tile_tasks[pass == 2], prev_t);
    }
    return 0;
}

void dav1d_task_frame_init(Dav1dFrameContext *const f) {
    const Dav1dContext *const c = f->c;
    struct TaskThreadData *const ttd = f->task_thread.ttd;

    atomic_store_explicit(&f->task_thread.init_done, 0, memory_order_relaxed);
    f->task_thread.task_cur_prev = NULL;
    const unsigned first = ttd->first;
    const unsigned idx = (unsigned)(f - c->fc);
    f->task_thread.seq = dav1d_task_seq_add(ttd->first_seq,
                                            idx >= first ? idx - first : idx + c->n_fc - first);
    // schedule init task, which will schedule the remaining tasks
    Dav1dTask *const t = &f->task_thread.init_task;
    t->type = DAV1D_TASK_TYPE_INIT;
    t->sby = 0;
    t->recon_progress = t->deblock_progress = 0;
    insert_task(f, t);
    if (!atomic_fetch_or_explicit(&ttd->cond_signaled, 1, memory_order_relaxed))
        pthread_cond_signal(&ttd->cond);
}

void dav1d_task_delayed_fg(Dav1dContext *const c, Dav1dPicture *const out,
                           const Dav1dPicture *const in)
{
    struct TaskThreadData *const ttd = &c->task_thread;
    ttd->delayed_fg.in = in;
    ttd->delayed_fg.out = out;
    ttd->delayed_fg.type = DAV1D_TASK_TYPE_FG_PREP;
    atomic_init(&ttd->delayed_fg.progress[0], 0);
    atomic_init(&ttd->delayed_fg.progress[1], 0);
    pthread_mutex_lock(&ttd->lock);
    ttd->delayed_fg.exec = 1;
    ttd->delayed_fg.finished = 0;
    pthread_cond_signal(&ttd->cond);
    do {
        pthread_cond_wait(&ttd->delayed_fg.cond, &ttd->lock);
    } while (!ttd->delayed_fg.finished);
    pthread_mutex_unlock(&ttd->lock);
}

static inline int ensure_progress(struct TaskThreadData *const ttd,
                                  Dav1dFrameContext *const f,
                                  Dav1dTask *const t, const enum TaskType type,
                                  atomic_int *const state, int *const target)
{
    // deblock_rows (non-LR portion) depends on deblock of previous sbrow,
    // so ensure that completed. if not, re-add to task-queue; else, fall-through
    int p1 = atomic_load_explicit(state, memory_order_acquire);
    if (p1 < t->sby) {
        t->type = type;
        t->recon_progress = t->deblock_progress = 0;
        *target = t->sby;
        add_pending(f, t, t);
        pthread_mutex_lock(&ttd->lock);
        return 1;
    }
    return 0;
}

static inline int check_tile(Dav1dTask *const t, Dav1dFrameContext *const f,
                             const int frame_mt)
{
    const int tp = t->type == DAV1D_TASK_TYPE_TILE_ENTROPY;
    const int tile_idx = (int)(t - f->task_thread.tile_tasks[tp]);
    Dav1dTileState *const ts = &f->ts[tile_idx];
    const int p1 = atomic_load_explicit(&ts->progress[tp], memory_order_relaxed);
    if (p1 < t->sby) return 1;
    if (p1 == TILE_ERROR)
        atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
    int error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
    if (!error && frame_mt && !tp) {
        const int p2 = atomic_load_explicit(&ts->progress[1], memory_order_acquire);
        if (p2 <= t->sby) return 1;
        if (p2 == TILE_ERROR)
            atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
    }
    if (!error && frame_mt && !IS_KEY_OR_INTRA(f->frame_hdr)) {
        // check reference state
        const Dav1dThreadPicture *p = &f->sr_cur;
        const int ss_ver = p->p.p.layout == DAV1D_PIXEL_LAYOUT_I420;
        const unsigned p_b = (t->sby + 1) << (f->sb_shift + 2);
        const int tile_sby = t->sby - (ts->tiling.row_start >> f->sb_shift);
        const int (*const lowest_px)[2] = ts->lowest_pixel[tile_sby];
        for (int n = t->deps_skip; n < 7; n++, t->deps_skip++) {
            unsigned lowest;
            if (tp) {
                if (!(f->frame_thread.entropy_refs & (1U << n))) continue;
                lowest = p_b;
            } else {
                // +8 is postfilter-induced delay
                const int y = lowest_px[n][0] == INT_MIN ? INT_MIN :
                              lowest_px[n][0] + 8;
                const int uv = lowest_px[n][1] == INT_MIN ? INT_MIN :
                               lowest_px[n][1] * (1 << ss_ver) + 8;
                const int max = imax(y, uv);
                if (max == INT_MIN) continue;
                lowest = iclip(max, 1, f->refp[n].p.p.h);
            }
            const unsigned p3 = atomic_load_explicit(&f->refp[n].progress[!tp],
                                                     memory_order_acquire);
            if (p3 < lowest) return 1;
            if (p3 == FRAME_ERROR)
                atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        }
    }
    return 0;
}

static inline int get_frame_progress(const Dav1dContext *const c,
                                     const Dav1dFrameContext *const f)
{
    unsigned frame_prog = c->n_fc > 1 ?
        atomic_load_explicit(&f->sr_cur.progress[1], memory_order_relaxed) : 0;
    if (frame_prog >= FRAME_ERROR)
        return f->sbh - 1;
    int idx = frame_prog >> (f->sb_shift + 7);
    int prog;
    do {
        atomic_uint *state = &f->frame_thread.frame_progress[idx];
        const unsigned val = ~atomic_load_explicit(state, memory_order_acquire);
        prog = val ? ctz(val) : 32;
        if (prog != 32) break;
        prog = 0;
    } while (++idx < f->frame_thread.prog_sz);
    return ((idx << 5) | prog) - 1;
}

// Returns the first executable init task, if any.
static inline Dav1dTask *find_init_task(const Dav1dContext *const c,
                                        struct TaskThreadData *const ttd,
                                        Dav1dFrameContext **const res_f)
{
    const unsigned first = ttd->first;
    for (unsigned i = 0; i < c->n_fc; i++) {
        Dav1dFrameContext *const f = &c->fc[(first + i) % c->n_fc];
        if (atomic_load_explicit(&f->task_thread.init_done, memory_order_relaxed)) continue;
        Dav1dTask *const t = f->task_thread.taskq;
        if (!t) continue;
        if (t->type == DAV1D_TASK_TYPE_INIT) {
            *res_f = f;
            return t;
        }
        assert(t->type == DAV1D_TASK_TYPE_INIT_CDF);
        const int p1 = f->in_cdf.progress ?
            atomic_load_explicit(f->in_cdf.progress, memory_order_acquire) : 1;
        if (p1) {
            if (p1 == TILE_ERROR)
                atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
            *res_f = f;
            return t;
        }
    }
    return NULL;
}

// Checks whether the dependencies of a (non-init) task are satisfied.
static inline int task_ready(const Dav1dContext *const c,
                             Dav1dFrameContext *const f, Dav1dTask *const t)
{
    if (t->type == DAV1D_TASK_TYPE_INIT_CDF) return 0;
    if (t->type == DAV1D_TASK_TYPE_TILE_ENTROPY ||
        t->type == DAV1D_TASK_TYPE_TILE_RECONSTRUCTION)
    {
        // if not bottom sbrow of tile, this task will be re-added
        // after it's finished
        return !check_tile(t, f, c->n_fc > 1);
    }
    if (t->recon_progress) {
        const int p = t->type == DAV1D_TASK_TYPE_ENTROPY_PROGRESS;
        int error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
        assert(!f->task_thread.done[p] || error);
        const int tile_row_base = f->frame_hdr->tiling.cols *
                                  f->frame_thread.next_tile_row[p];
        if (p) {
            atomic_int *const prog = &f->frame_thread.entropy_progress;
            const int p1 = atomic_load_explicit(prog, memory_order_acquire);
            if (p1 < t->sby) return 0;
            if (p1 == TILE_ERROR)
                atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        }
        for (int tc = 0; tc < f->frame_hdr->tiling.cols; tc++) {
            Dav1dTileState *const ts = &f->ts[tile_row_base + tc];
            const int p2 = atomic_load_explicit(&ts->progress[p], memory_order_acquire);
            if (p2 < t->recon_progress) return 0;
            if (p2 == TILE_ERROR)
                atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        }
        return 1;
    }
    if (t->type == DAV1D_TASK_TYPE_CDEF) {
        atomic_uint *prog = f->frame_thread.copy_lpf_progress;
        const int p1 = atomic_load_explicit(&prog[(t->sby - 1) >> 5], memory_order_acquire);
        return !!(p1 & (1U << ((t->sby - 1) & 31)));
    }
    assert(t->deblock_progress);
    const int p1 = atomic_load_explicit(&f->frame_thread.deblock_progress, memory_order_acquire);
    if (p1 >= t->deblock_progress) {
        if (p1 == TILE_ERROR)
            atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        return 1;
    }
    return 0;
}

// Scans the task queue, starting at the cur pointer, for the first executable
// decoding task. Non-executable tasks that are skipped advance the cur pointer.
static Dav1dTask *find_task(const Dav1dContext *const c,
                            struct TaskThreadData *const ttd,
                            Dav1dFrameContext **const res_f,
                            Dav1dTask **const res_prev_t)
{
    const unsigned first = ttd->first;
    while (ttd->cur < c->n_fc) {
        const unsigned cur = ttd->cur;
        Dav1dFrameContext *const f = &c->fc[(first + cur) % c->n_fc];
        // merging can move cur back to an earlier frame
        if (merge_pending_frame(f) && ttd->cur != cur) continue;
        Dav1dTask *prev_t = f->task_thread.task_cur_prev;
        for (Dav1dTask *t = prev_t ? prev_t->next : f->task_thread.taskq;
             t; prev_t = t, t = t->next)
        {
            if (task_ready(c, f, t)) {
                *res_f = f;
                *res_prev_t = prev_t;
                return t;
            }
            f->task_thread.task_cur_prev = t;
        }
        ttd->cur++;
    }
    return NULL;
}

static int has_ready_task(const Dav1dContext *const c,
                          struct TaskThreadData *const ttd)
{
    if (ttd->delayed_fg.exec) return 1;
    Dav1dFrameContext *f;
    Dav1dTask *prev_t;
    if (c->n_fc > 1 && find_init_task(c, ttd, &f)) return 1;
    merge_pending(c);
    reset_task_cur(c, ttd, NULL);
    return !!find_task(c, ttd, &f, &prev_t);
}

static void unlock_and_signal(const Dav1dContext *const c,
                              struct TaskThreadData *const ttd)
{
    const int signal = !atomic_load_explicit(&ttd->cond_signaled, memory_order_relaxed) &&
                       has_ready_task(c, ttd);
    if (signal) atomic_store_explicit(&ttd->cond_signaled, 1, memory_order_relaxed);
    pthread_mutex_unlock(&ttd->lock);
    if (signal) pthread_cond_signal(&ttd->cond);
}

// Wakes up another thread if there's a task ready for execution and no other
// thread is already in the process of being woken up. If the lock is busy,
// signal without checking for work rather than waiting for it.
static void signal_if_ready(const Dav1dContext *const c,
                            struct TaskThreadData *const ttd)
{
    if (atomic_load_explicit(&ttd->cond_signaled, memory_order_relaxed)) return;
    if (!pthread_mutex_trylock(&ttd->lock))
        unlock_and_signal(c, ttd);
    else if (!atomic_fetch_or_explicit(&ttd->cond_signaled, 1, memory_order_relaxed))
        pthread_cond_signal(&ttd->cond);
}

static inline void finish_frame(Dav1dFrameContext *const f, const int res) {
    dav1d_decode_frame_exit(f, res);
    f->n_tile_data = 0;
    pthread_cond_signal(&f->task_thread.cond);
}

static inline void complete_task(Dav1dFrameContext *const f) {
    if (--f->task_thread.task_counter || !f->task_thread.done[0] ||
        (f->c->n_fc > 1 && !f->task_thread.done[1]))
    {
        return;
    }
    const int error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
    finish_frame(f, error == 1 ? DAV1D_ERR(EINVAL) : error ? DAV1D_ERR(ENOMEM) : 0);
}

static inline void abort_frame(Dav1dFrameContext *const f, const int error) {
    atomic_store_explicit(&f->task_thread.error, error == DAV1D_ERR(EINVAL) ? 1 : -1,
                          memory_order_relaxed);
    f->task_thread.task_counter = 0;
    f->task_thread.done[0] = 1;
    f->task_thread.done[1] = 1;
    atomic_store_explicit(&f->sr_cur.progress[0], FRAME_ERROR, memory_order_relaxed);
    atomic_store_explicit(&f->sr_cur.progress[1], FRAME_ERROR, memory_order_relaxed);
    finish_frame(f, error);
}

static inline void delayed_fg_task(const Dav1dContext *const c,
                                   struct TaskThreadData *const ttd)
{
    const Dav1dPicture *const in = ttd->delayed_fg.in;
    Dav1dPicture *const out = ttd->delayed_fg.out;
#if CONFIG_16BPC
    int off;
    if (out->p.bpc != 8)
        off = (out->p.bpc >> 1) - 4;
#endif
    switch (ttd->delayed_fg.type) {
    case DAV1D_TASK_TYPE_FG_PREP:
        ttd->delayed_fg.exec = 0;
        unlock_and_signal(c, ttd);
        switch (out->p.bpc) {
#if CONFIG_8BPC
        case 8:
            dav1d_prep_grain_8bpc(&c->dsp[0].fg, out, in,
                                  ttd->delayed_fg.scaling_8bpc,
                                  ttd->delayed_fg.grain_lut_8bpc);
            break;
#endif
#if CONFIG_16BPC
        case 10:
        case 12:
            dav1d_prep_grain_16bpc(&c->dsp[off].fg, out, in,
                                   ttd->delayed_fg.scaling_16bpc,
                                   ttd->delayed_fg.grain_lut_16bpc);
            break;
#endif
        default: abort();
        }
        ttd->delayed_fg.type = DAV1D_TASK_TYPE_FG_APPLY;
        pthread_mutex_lock(&ttd->lock);
        ttd->delayed_fg.exec = 1;
        // fall-through
    case DAV1D_TASK_TYPE_FG_APPLY:;
        int row = atomic_fetch_add_explicit(&ttd->delayed_fg.progress[0], 1, memory_order_relaxed);
        pthread_mutex_unlock(&ttd->lock);
        int progmax = (out->p.h + FG_BLOCK_SIZE - 1) / FG_BLOCK_SIZE;
        while (row < progmax) {
            if (row + 1 < progmax)
                pthread_cond_signal(&ttd->cond);
            else {
                pthread_mutex_lock(&ttd->lock);
                ttd->delayed_fg.exec = 0;
                pthread_mutex_unlock(&ttd->lock);
            }
            switch (out->p.bpc) {
#if CONFIG_8BPC
            case 8:
                dav1d_apply_grain_row_8bpc(&c->dsp[0].fg, out, in,
                                           ttd->delayed_fg.scaling_8bpc,
                                           ttd->delayed_fg.grain_lut_8bpc, row);
                break;
#endif
#if CONFIG_16BPC
            case 10:
            case 12:
                dav1d_apply_grain_row_16bpc(&c->dsp[off].fg, out, in,
                                            ttd->delayed_fg.scaling_16bpc,
                                            ttd->delayed_fg.grain_lut_16bpc, row);
                break;
#endif
            default: abort();
            }
            row = atomic_fetch_add_explicit(&ttd->delayed_fg.progress[0], 1, memory_order_relaxed);
            atomic_fetch_add_explicit(&ttd->delayed_fg.progress[1], 1, memory_order_release);
        }
        pthread_mutex_lock(&ttd->lock);
        ttd->delayed_fg.exec = 0;
        int done = atomic_fetch_add_explicit(&ttd->delayed_fg.progress[1], 1,
                                             memory_order_acquire) + 1;
        progmax = atomic_load_explicit(&ttd->delayed_fg.progress[0], memory_order_relaxed);
        // signal for completion only once the last runner reaches this
        if (done >= progmax) {
            ttd->delayed_fg.finished = 1;
            pthread_cond_signal(&ttd->delayed_fg.cond);
        }
        break;
    default: abort();
    }
}

void *dav1d_worker_task(void *data) {
    Dav1dTaskContext *const tc = data;
    const Dav1dContext *const c = tc->c;
    struct TaskThreadData *const ttd = tc->task_thread.ttd;

    dav1d_set_thread_name("dav1d-worker");

    pthread_mutex_lock(&ttd->lock);
    for (;;) {
        if (tc->task_thread.die) break;
        if (atomic_load_explicit(c->flush, memory_order_relaxed)) goto park;

        merge_pending(c);
        if (ttd->delayed_fg.exec) { // run delayed film grain first
            delayed_fg_task(c, ttd);
            continue;
        }
        Dav1dFrameContext *f;
        Dav1dTask *t, *prev_t = NULL;
        if (c->n_fc > 1) { // run init tasks second
            t = find_init_task(c, ttd, &f);
            if (t) goto found;
        }
        t = find_task(c, ttd, &f, &prev_t); // run decoding tasks last
        if (t) {
            if (t->recon_progress && t->sby + 1 < f->sbh) {
                assert(t->type == DAV1D_TASK_TYPE_ENTROPY_PROGRESS ||
                       t->type == DAV1D_TASK_TYPE_DEBLOCK_COLS ||
                       t->type == DAV1D_TASK_TYPE_DEBLOCK_ROWS ||
                       t->type == DAV1D_TASK_TYPE_SUPER_RESOLUTION ||
                       t->type == DAV1D_TASK_TYPE_RECONSTRUCTION_PROGRESS);
                // add sby+1 to list to replace this one
                const int p = t->type == DAV1D_TASK_TYPE_ENTROPY_PROGRESS;
                Dav1dTask *next_t = &t[1];
                *next_t = *t;
                next_t->sby++;
                const int ntr = f->frame_thread.next_tile_row[p] + 1;
                const int start = f->frame_hdr->tiling.row_start_sb[ntr];
                if (next_t->sby == start)
                    f->frame_thread.next_tile_row[p] = ntr;
                next_t->recon_progress = next_t->sby + 1;
                insert_task(f, next_t);
            }
            goto found;
        }
        if (reset_task_cur(c, ttd, NULL)) continue;
        if (merge_pending(c)) continue;
    park:
        tc->task_thread.flushed = 1;
        pthread_cond_signal(&tc->task_thread.td.cond);
        // we want to be woken up next time progress is signaled
        atomic_store_explicit(&ttd->cond_signaled, 0, memory_order_relaxed);
        pthread_cond_wait(&ttd->cond, &ttd->lock);
        atomic_store_explicit(&ttd->cond_signaled, 0, memory_order_relaxed);
        tc->task_thread.flushed = 0;
        reset_task_cur(c, ttd, NULL);
        continue;

    found:
        // remove t from list
        if (prev_t) prev_t->next = t->next;
        else f->task_thread.taskq = t->next;
        if (t->type > DAV1D_TASK_TYPE_INIT_CDF && !f->task_thread.taskq)
            ttd->cur++;
        t->next = NULL;
        // Only wake up another thread if there's more work available and no
        // other thread is already in the process of being woken up (it will
        // in turn wake up the next one if needed). Waking up threads only for
        // them to go straight back to sleep is expensive and causes a lot of
        // lock contention. Since we always come back here after executing the
        // task, not waking anyone can't cause tasks to get stuck in the queue.
        unlock_and_signal(c, ttd);
    found_unlocked:;
        if (atomic_load_explicit(c->flush, memory_order_relaxed))
            atomic_fetch_or_explicit(&f->task_thread.error, 1, memory_order_relaxed);
        int error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);

        // run it
        tc->f = f;
        int sby = t->sby;
        switch (t->type) {
        case DAV1D_TASK_TYPE_INIT: {
            assert(c->n_fc > 1);
            int res = dav1d_decode_frame_init(f);
            int p1 = f->in_cdf.progress ?
                atomic_load_explicit(f->in_cdf.progress, memory_order_acquire) : 1;
            if (res || p1 == TILE_ERROR) {
                pthread_mutex_lock(&ttd->lock);
                abort_frame(f, res ? res : DAV1D_ERR(EINVAL));
                reset_task_cur(c, ttd, f);
            } else {
                t->type = DAV1D_TASK_TYPE_INIT_CDF;
                if (p1) goto found_unlocked;
                add_pending(f, t, t);
                pthread_mutex_lock(&ttd->lock);
            }
            continue;
        }
        case DAV1D_TASK_TYPE_INIT_CDF: {
            assert(c->n_fc > 1);
            int res = DAV1D_ERR(EINVAL);
            if (!atomic_load_explicit(&f->task_thread.error, memory_order_relaxed))
                res = dav1d_decode_frame_init_cdf(f);
            for (int p = 1; p <= 2 && !res; p++)
                res = dav1d_task_create_tile_sbrow(f, p, 0);
            pthread_mutex_lock(&ttd->lock);
            if (res) {
                abort_frame(f, res);
                reset_task_cur(c, ttd, f);
                atomic_store_explicit(&f->task_thread.init_done, 1, memory_order_relaxed);
            }
            continue;
        }
        case DAV1D_TASK_TYPE_TILE_ENTROPY:
        case DAV1D_TASK_TYPE_TILE_RECONSTRUCTION: {
            const int p = t->type == DAV1D_TASK_TYPE_TILE_ENTROPY;
            const int tile_idx = (int)(t - f->task_thread.tile_tasks[p]);
            Dav1dTileState *const ts = &f->ts[tile_idx];

            tc->ts = ts;
            tc->by = sby << f->sb_shift;
            const int uses_2pass = c->n_fc > 1;
            tc->frame_thread.pass = !uses_2pass ? 0 :
                1 + (t->type == DAV1D_TASK_TYPE_TILE_RECONSTRUCTION);
            if (!error) error = dav1d_decode_tile_sbrow(tc);
            const int progress = error ? TILE_ERROR : 1 + sby;

            // signal progress
            if (error)
                atomic_fetch_or_explicit(&f->task_thread.error, error, memory_order_relaxed);
            if (((sby + 1) << f->sb_shift) < ts->tiling.row_end) {
                t->sby++;
                t->deps_skip = 0;
                atomic_store_explicit(&ts->progress[p], progress, memory_order_release);
                if (p && !check_tile(t, f, uses_2pass)) {
                    reset_task_cur_async(ttd, f);
                    signal_if_ready(c, ttd);
                    goto found_unlocked;
                }
                add_pending(f, t, t);
                pthread_mutex_lock(&ttd->lock);
            } else {
                if (f->frame_hdr->refresh_context &&
                    tc->frame_thread.pass <= 1 &&
                    f->frame_hdr->tiling.update == tile_idx)
                {
                    error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
                    if (!error)
                        dav1d_cdf_thread_update(f->frame_hdr, f->out_cdf.data.cdf,
                                                &f->ts[f->frame_hdr->tiling.update].cdf);
                    if (c->n_fc > 1)
                        atomic_store_explicit(f->out_cdf.progress, error ? TILE_ERROR : 1,
                                              memory_order_release);
                }
                pthread_mutex_lock(&ttd->lock);
                atomic_store_explicit(&ts->progress[p], progress, memory_order_relaxed);
                reset_task_cur(c, ttd, f);
                complete_task(f);
                assert(f->task_thread.task_counter >= 0);
            }
            continue;
        }
        case DAV1D_TASK_TYPE_DEBLOCK_COLS:
            if (!atomic_load_explicit(&f->task_thread.error, memory_order_relaxed))
                f->bd_fn.filter_sbrow_deblock_cols(f, sby);
            if (ensure_progress(ttd, f, t, DAV1D_TASK_TYPE_DEBLOCK_ROWS,
                                &f->frame_thread.deblock_progress,
                                &t->deblock_progress)) continue;
            // fall-through
        case DAV1D_TASK_TYPE_DEBLOCK_ROWS:
            if (!atomic_load_explicit(&f->task_thread.error, memory_order_relaxed))
                f->bd_fn.filter_sbrow_deblock_rows(f, sby);
            // signal deblock progress
            if (f->frame_hdr->loopfilter.level_y[0] ||
                f->frame_hdr->loopfilter.level_y[1])
            {
                error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
                atomic_store_explicit(&f->frame_thread.deblock_progress,
                                      error ? TILE_ERROR : sby + 1, memory_order_release);
                reset_task_cur_async(ttd, f);
                signal_if_ready(c, ttd);
            } else if (f->lf.cdef_planes || f->lf.restore_planes) {
                atomic_fetch_or_explicit(&f->frame_thread.copy_lpf_progress[sby >> 5],
                                         1U << (sby & 31), memory_order_release);
                // CDEF needs the top buffer to be saved by lr_copy_lpf of the
                // previous sbrow
                if (sby) {
                    int prog =
                        atomic_load_explicit(&f->frame_thread.copy_lpf_progress[(sby - 1) >> 5],
                                             memory_order_acquire);
                    if (~prog & (1U << ((sby - 1) & 31))) {
                        t->type = DAV1D_TASK_TYPE_CDEF;
                        t->recon_progress = t->deblock_progress = 0;
                        add_pending(f, t, t);
                        pthread_mutex_lock(&ttd->lock);
                        continue;
                    }
                }
            }
            // fall-through
        case DAV1D_TASK_TYPE_CDEF:
            if (f->lf.cdef_planes &&
                !atomic_load_explicit(&f->task_thread.error, memory_order_relaxed))
            {
                f->bd_fn.filter_sbrow_cdef(tc, sby);
            }
            // fall-through
        case DAV1D_TASK_TYPE_SUPER_RESOLUTION:
            if (f->frame_hdr->width[0] != f->frame_hdr->width[1])
                if (!atomic_load_explicit(&f->task_thread.error, memory_order_relaxed))
                    f->bd_fn.filter_sbrow_resize(f, sby);
            // fall-through
        case DAV1D_TASK_TYPE_LOOP_RESTORATION:
            if (!atomic_load_explicit(&f->task_thread.error, memory_order_relaxed) &&
                f->lf.restore_planes)
            {
                f->bd_fn.filter_sbrow_lr(f, sby);
            }
            // fall-through
        case DAV1D_TASK_TYPE_RECONSTRUCTION_PROGRESS:
            // dummy to cover for no post-filters
        case DAV1D_TASK_TYPE_ENTROPY_PROGRESS:
            // dummy to convert tile progress to frame
            break;
        default: abort();
        }
        // if task completed [typically LR], signal picture progress as per below
        const int sbh = f->sbh;
        const int sbsz = f->sb_step * 4;
        if (t->type == DAV1D_TASK_TYPE_ENTROPY_PROGRESS) {
            error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
            const unsigned y = sby + 1 == sbh ? UINT_MAX : (unsigned)(sby + 1) * sbsz;
            assert(c->n_fc > 1);
            atomic_store_explicit(&f->sr_cur.progress[0], error ? FRAME_ERROR : y,
                                  memory_order_release);
            atomic_store_explicit(&f->frame_thread.entropy_progress,
                                  error ? TILE_ERROR : sby + 1, memory_order_release);
            pthread_mutex_lock(&ttd->lock);
            if (sby + 1 == sbh)
                f->task_thread.done[1] = 1;
            complete_task(f);
            reset_task_cur(c, ttd, f);
            continue;
        }
    // t->type != DAV1D_TASK_TYPE_ENTROPY_PROGRESS
        atomic_fetch_or_explicit(&f->frame_thread.frame_progress[sby >> 5],
                                 1U << (sby & 31), memory_order_release);
        pthread_mutex_lock(&ttd->lock);
        sby = get_frame_progress(c, f);
        error = atomic_load_explicit(&f->task_thread.error, memory_order_relaxed);
        const unsigned y = sby + 1 == sbh ? UINT_MAX : (unsigned)(sby + 1) * sbsz;
        if (c->n_fc > 1)
            atomic_store_explicit(&f->sr_cur.progress[1], error ? FRAME_ERROR : y,
                                  memory_order_relaxed);
        if (sby + 1 == sbh)
            f->task_thread.done[0] = 1;
        complete_task(f);
        reset_task_cur(c, ttd, f);
    }
    pthread_mutex_unlock(&ttd->lock);

    return NULL;
}
