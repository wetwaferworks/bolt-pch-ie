/* Bolt PCHIE (C port) - TESLA-manner watcher. Port of TeslaWatcher.h (7227c05). No mutex, no wall clock. */
#include "pchie_c/tesla_watcher.h"
#include "pchie_c/chain.h"
#include <stdlib.h>
#include <string.h>

const char *pchie_tesla_flag_name(pchie_tesla_flag f) {
    switch (f) {
        case PCHIE_TESLA_LATE: return "late";
        case PCHIE_TESLA_BAD_MAC: return "bad-mac";
        case PCHIE_TESLA_WRONG_KEY: return "wrong-key";
        case PCHIE_TESLA_EARLY_DISCLOSURE: return "early-disclosure";
        case PCHIE_TESLA_GAP: return "gap";
        case PCHIE_TESLA_BAD_INTERVAL: return "bad-interval";
        case PCHIE_TESLA_DUPLICATE: return "duplicate";
        case PCHIE_TESLA_OUT_OF_RANGE: return "out-of-range";
        case PCHIE_TESLA_TOO_LONG: return "too-long";
        case PCHIE_TESLA_AFTER_END: return "after-end";
    }
    return "unknown";
}

void pchie_tesla_watch_result_init(pchie_tesla_watch_result *r) {
    memset(r, 0, sizeof *r);
    r->authentic = true;
    r->failed_at = ~0ull;
}
void pchie_tesla_watch_result_free(pchie_tesla_watch_result *r) {
    if (!r) return;
    free(r->released);
    free(r->gaps);
    free(r->flags);
    memset(r, 0, sizeof *r);
}

static void flag(pchie_tesla_watcher *w, pchie_tesla_flag f, uint64_t step, uint32_t interval) {
    if (w->result.n_flags >= PCHIE_TESLA_MAX_FLAGS) return;
    if (w->result.n_flags == w->result.cap_flags) {
        const size_t c = w->result.cap_flags ? w->result.cap_flags * 2 : 16;
        pchie_tesla_flag_event *p = realloc(w->result.flags, c * sizeof *p);
        if (!p) return;
        w->result.flags = p;
        w->result.cap_flags = c;
    }
    w->result.flags[w->result.n_flags].flag = f;
    w->result.flags[w->result.n_flags].step_index = step;
    w->result.flags[w->result.n_flags].interval_index = interval;
    ++w->result.n_flags;
}
static void stop(pchie_tesla_watcher *w) {
    w->stopped = true;
    for (size_t i = 0; i < w->n_buf; ++i) {
        free(w->buf[i].items);
        w->buf[i].items = NULL;
        w->buf[i].n = w->buf[i].cap = 0;
    }
    free(w->buf);
    w->buf = NULL;
    w->n_buf = w->cap_buf = 0;
}
static void fail_at(pchie_tesla_watcher *w, uint64_t step) {
    if (step < w->result.failed_at) w->result.failed_at = step;
    size_t n = 0;
    for (size_t i = 0; i < w->result.n_released; ++i)
        if (w->result.released[i].step_index < w->result.failed_at) {
            if (n != i) w->result.released[n] = w->result.released[i];
            ++n;
        }
    w->result.n_released = n;
}
static bool count_packet(pchie_tesla_watcher *w) {
    if (++w->packets <= w->lim.max_packets) return true;
    flag(w, PCHIE_TESLA_TOO_LONG, 0, 0);
    stop(w);
    return false;
}
static bool key_known(const pchie_tesla_watcher *w, uint32_t i) {
    return i < w->n_keys && w->keys_known[i];
}
static bool disclosed_key_belongs(const pchie_tesla_watcher *w, const uint8_t key[32], uint32_t i) {
    if ((int64_t)i <= w->top_known) return i < w->n_keys && memcmp(key, w->keys[i], 32) == 0;
    if (w->top_known < 0) return pchie_tesla_key_belongs(key, 32, i, w->commitment, 32);
    uint8_t x[32], y[32];
    memcpy(x, key, 32);
    for (int64_t n = (int64_t)i; n > w->top_known; --n) {
        pchie_tesla_chain_step(x, y);
        memcpy(x, y, 32);
    }
    const bool ok = memcmp(x, w->keys[(size_t)w->top_known], 32) == 0;
    pchie_wipe(x, 32);
    pchie_wipe(y, 32);
    return ok;
}
static bool disclosure_is_due(const pchie_tesla_watcher *w, uint32_t j) {
    if (w->steps_ended) {
        if (!w->saw_step) return false;
        const uint32_t L = (uint32_t)(w->highest_step_seen / w->sch.I);
        return j <= L;
    }
    const uint64_t due_after = (uint64_t)(j + w->sch.d + 1) * w->sch.I - 1;
    return w->saw_step && w->highest_step_seen >= due_after;
}
static bool install_key(pchie_tesla_watcher *w, uint32_t i, const uint8_t key[32]) {
    if (w->n_keys <= i) {
        const size_t n = (size_t)i + 1;
        uint8_t (*nk)[32] = realloc(w->keys, n * 32);
        uint8_t *kk = realloc(w->keys_known, n);
        if (!nk || !kk) { free(nk == w->keys ? NULL : nk); free(kk == w->keys_known ? NULL : kk); return false; }
        memset((uint8_t *)nk + w->n_keys * 32, 0, (n - w->n_keys) * 32);
        memset(kk + w->n_keys, 0, n - w->n_keys);
        w->keys = nk;
        w->keys_known = kk;
        w->n_keys = n;
    }
    if (!w->keys_known[i]) {
        memcpy(w->keys[i], key, 32);
        w->keys_known[i] = 1;
    }
    return true;
}
static int cmp_buf_step(const void *a, const void *b) {
    const uint64_t sa = ((const pchie_tesla_buffered *)a)->packet.step_index;
    const uint64_t sb = ((const pchie_tesla_buffered *)b)->packet.step_index;
    return sa < sb ? -1 : (sa > sb ? 1 : 0);
}
static int cmp_rel_step(const void *a, const void *b) {
    const uint64_t sa = ((const pchie_tesla_released *)a)->step_index;
    const uint64_t sb = ((const pchie_tesla_released *)b)->step_index;
    return sa < sb ? -1 : (sa > sb ? 1 : 0);
}
static pchie_tesla_bucket *bucket_of(pchie_tesla_watcher *w, uint32_t interval, bool create) {
    for (size_t i = 0; i < w->n_buf; ++i)
        if (w->buf[i].interval == interval) return &w->buf[i];
    if (!create) return NULL;
    if (w->n_buf == w->cap_buf) {
        const size_t c = w->cap_buf ? w->cap_buf * 2 : 8;
        pchie_tesla_bucket *p = realloc(w->buf, c * sizeof *p);
        if (!p) return NULL;
        w->buf = p;
        w->cap_buf = c;
    }
    pchie_tesla_bucket *b = &w->buf[w->n_buf++];
    memset(b, 0, sizeof *b);
    b->interval = interval;
    return b;
}
static void verify_interval(pchie_tesla_watcher *w, uint32_t i) {
    pchie_tesla_bucket *b = bucket_of(w, i, false);
    if (!b) return;
    if (b->n) qsort(b->items, b->n, sizeof *b->items, cmp_buf_step);
    uint8_t mk[32];
    pchie_tesla_mac_key(w->keys[i], mk);
    for (size_t k = 0; k < b->n; ++k) {
        const pchie_tesla_step *p = &b->items[k].packet;
        if (p->step_index >= w->result.failed_at) continue;
        uint8_t got[32];
        pchie_tesla_step_mac(mk, p, got);
        if (!pchie_ct_equal(got, 32, p->mac, p->mac_len)) {
            flag(w, PCHIE_TESLA_BAD_MAC, p->step_index, i);
            fail_at(w, p->step_index);
            continue;
        }
        if (w->result.n_released == w->result.cap_released) {
            const size_t c = w->result.cap_released ? w->result.cap_released * 2 : 16;
            pchie_tesla_released *np = realloc(w->result.released, c * sizeof *np);
            if (!np) continue;
            w->result.released = np;
            w->result.cap_released = c;
        }
        pchie_tesla_released *r = &w->result.released[w->result.n_released++];
        memset(r, 0, sizeof *r);
        r->step_index = p->step_index;
        r->interval_index = p->interval_index;
        r->seal_len = p->seal_len;
        memcpy(r->seal, p->seal, p->seal_len);
        r->payload_len = p->payload_len;
        memcpy(r->payload_hash, p->payload_hash, p->payload_len);
    }
    pchie_wipe(mk, 32);
    /* erase bucket: swap with last */
    free(b->items);
    *b = w->buf[w->n_buf - 1];
    --w->n_buf;
    if (w->result.n_released)
        qsort(w->result.released, w->result.n_released, sizeof *w->result.released, cmp_rel_step);
}

bool pchie_tesla_watcher_init(pchie_tesla_watcher *w, const uint8_t *commitment, size_t clen, pchie_tesla_schedule sch,
                              pchie_tesla_watch_limits lim, const char **err) {
    memset(w, 0, sizeof *w);
    pchie_tesla_watch_result_init(&w->result);
    w->top_known = -1;
    if (!pchie_tesla_schedule_check(sch, err)) return false;
    if (clen != 32) { if (err) *err = "TESLA watcher: commitment must be 32 bytes"; return false; }
    if (lim.max_intervals == 0 || lim.max_intervals > (1u << 20)) {
        if (err) *err = "TESLA watcher: max_intervals out of range";
        return false;
    }
    memcpy(w->commitment, commitment, 32);
    w->sch = sch;
    w->lim = lim;
    w->max_steps = (uint64_t)lim.max_intervals * sch.I;
    if (w->max_steps > PCHIE_TESLA_MAX_STEPS) w->max_steps = PCHIE_TESLA_MAX_STEPS;
    if (w->lim.max_packets == 0) w->lim.max_packets = w->max_steps + 2ull * lim.max_intervals + 64;
    if (err) *err = "";
    return true;
}
void pchie_tesla_watcher_free(pchie_tesla_watcher *w) {
    if (!w) return;
    stop(w);
    free(w->seen);
    if (w->keys) pchie_wipe(w->keys, w->n_keys * 32);
    free(w->keys);
    free(w->keys_known);
    pchie_tesla_watch_result_free(&w->result);
    memset(w, 0, sizeof *w);
}
void pchie_tesla_watcher_accept_step(pchie_tesla_watcher *w, const pchie_tesla_step *p) {
    if (w->stopped) return;
    if (!count_packet(w)) return;
    if (w->steps_ended) {
        flag(w, PCHIE_TESLA_AFTER_END, p->step_index, p->interval_index);
        fail_at(w, 0);
        stop(w);
        return;
    }
    (void)w->arrival++;
    if (p->step_index >= w->max_steps || p->interval_index >= w->lim.max_intervals) {
        flag(w, PCHIE_TESLA_OUT_OF_RANGE, p->step_index, p->interval_index);
        stop(w);
        return;
    }
    if (p->interval_index != (uint32_t)(p->step_index / w->sch.I)) {
        flag(w, PCHIE_TESLA_BAD_INTERVAL, p->step_index, p->interval_index);
        fail_at(w, p->step_index);
        return;
    }
    if (w->seen_n <= p->step_index) {
        const size_t n = (size_t)p->step_index + 1;
        uint8_t *s = realloc(w->seen, n);
        if (!s) return;
        memset(s + w->seen_n, 0, n - w->seen_n);
        w->seen = s;
        w->seen_n = n;
    }
    if (w->seen[p->step_index]) {
        flag(w, PCHIE_TESLA_DUPLICATE, p->step_index, p->interval_index);
        fail_at(w, p->step_index);
        return;
    }
    w->seen[p->step_index] = 1;
    if (!w->saw_step || p->step_index > w->highest_step_seen) w->highest_step_seen = p->step_index;
    w->saw_step = true;
    if (key_known(w, p->interval_index)) {
        flag(w, PCHIE_TESLA_LATE, p->step_index, p->interval_index);
        fail_at(w, p->step_index);
        return;
    }
    pchie_tesla_bucket *b = bucket_of(w, p->interval_index, true);
    if (!b) return;
    if (b->n == b->cap) {
        const size_t c = b->cap ? b->cap * 2 : 8;
        pchie_tesla_buffered *it = realloc(b->items, c * sizeof *it);
        if (!it) return;
        b->items = it;
        b->cap = c;
    }
    b->items[b->n].arrival = w->arrival - 1;
    b->items[b->n].packet = *p;
    ++b->n;
}
void pchie_tesla_watcher_accept_disclosure(pchie_tesla_watcher *w, const pchie_tesla_disclosure *d) {
    if (w->stopped) return;
    if (!count_packet(w)) return;
    w->arrival++;
    if (d->interval_index >= w->lim.max_intervals) {
        flag(w, PCHIE_TESLA_OUT_OF_RANGE, 0, d->interval_index);
        stop(w);
        return;
    }
    if (!disclosed_key_belongs(w, d->key, d->interval_index)) {
        flag(w, PCHIE_TESLA_WRONG_KEY, 0, d->interval_index);
        w->result.authentic = false;
        w->stopped = true;
        return;
    }
    if (!disclosure_is_due(w, d->interval_index)) flag(w, PCHIE_TESLA_EARLY_DISCLOSURE, 0, d->interval_index);
    if ((int64_t)d->interval_index <= w->top_known) return;
    uint8_t cur[32];
    memcpy(cur, d->key, 32);
    for (int64_t j = (int64_t)d->interval_index; j > w->top_known; --j) {
        if (j < (int64_t)d->interval_index) {
            uint8_t nxt[32];
            pchie_tesla_chain_step(cur, nxt);
            memcpy(cur, nxt, 32);
            pchie_wipe(nxt, 32);
        }
        (void)install_key(w, (uint32_t)j, cur);
        verify_interval(w, (uint32_t)j);
    }
    pchie_wipe(cur, 32);
    w->top_known = (int64_t)d->interval_index;
}
void pchie_tesla_watcher_note_end_of_steps(pchie_tesla_watcher *w) {
    if (w->stopped) return;
    if (w->steps_ended) {
        flag(w, PCHIE_TESLA_AFTER_END, 0, 0);
        fail_at(w, 0);
        stop(w);
        return;
    }
    w->steps_ended = true;
}
static bool result_copy(pchie_tesla_watch_result *dst, const pchie_tesla_watch_result *src) {
    pchie_tesla_watch_result_free(dst);
    *dst = *src;
    dst->released = NULL;
    dst->flags = NULL;
    dst->gaps = NULL;
    dst->cap_released = dst->n_released;
    dst->cap_flags = dst->n_flags;
    if (src->n_released) {
        dst->released = malloc(src->n_released * sizeof *dst->released);
        if (!dst->released) return false;
        memcpy(dst->released, src->released, src->n_released * sizeof *dst->released);
    }
    if (src->n_flags) {
        dst->flags = malloc(src->n_flags * sizeof *dst->flags);
        if (!dst->flags) return false;
        memcpy(dst->flags, src->flags, src->n_flags * sizeof *dst->flags);
    }
    if (src->n_gaps) {
        dst->gaps = malloc(src->n_gaps * sizeof *dst->gaps);
        if (!dst->gaps) return false;
        memcpy(dst->gaps, src->gaps, src->n_gaps * sizeof *dst->gaps);
    }
    return true;
}
bool pchie_tesla_watcher_finish(pchie_tesla_watcher *w, pchie_tesla_watch_result *out) {
    if (w->saw_step || w->result.n_released) {
        const uint64_t last = w->saw_step ? w->highest_step_seen : 0;
        const uint64_t end = w->saw_step ? last + 1 : 0;
        uint8_t *have = NULL;
        size_t have_n = 0;
        for (size_t i = 0; i < w->result.n_released; ++i) {
            const pchie_tesla_released *r = &w->result.released[i];
            if (r->step_index >= w->max_steps) continue;
            if (have_n <= r->step_index) {
                const size_t n = (size_t)r->step_index + 1;
                uint8_t *p = realloc(have, n);
                if (!p) { free(have); return false; }
                memset(p + have_n, 0, n - have_n);
                have = p;
                have_n = n;
            }
            if (have[r->step_index]) {
                flag(w, PCHIE_TESLA_DUPLICATE, r->step_index, r->interval_index);
                if (r->step_index < w->result.failed_at) w->result.failed_at = r->step_index;
            }
            have[r->step_index] = 1;
        }
        if (!w->result.gaps) {
            w->result.gaps = malloc(PCHIE_TESLA_MAX_GAP_INDICES * sizeof *w->result.gaps);
            if (!w->result.gaps) { free(have); return false; }
        }
        for (uint64_t s = 0; s < end; ++s) {
            const bool released = s < have_n && have[s];
            if (!released && s < w->result.failed_at) {
                if (w->result.n_gaps < PCHIE_TESLA_MAX_GAP_INDICES) w->result.gaps[w->result.n_gaps++] = s;
                ++w->result.gap_count;
                flag(w, PCHIE_TESLA_GAP, s, (uint32_t)(s / w->sch.I));
            }
        }
        free(have);
    }
    w->result.all_verified = w->result.authentic && w->result.gap_count == 0 && w->result.n_gaps == 0 &&
                             w->result.failed_at == ~0ull && w->result.n_released > 0;
    if (w->result.n_flags || w->stopped) w->result.all_verified = false;
    return result_copy(out, &w->result);
}
const pchie_tesla_watch_result *pchie_tesla_watcher_snapshot(const pchie_tesla_watcher *w) { return &w->result; }
