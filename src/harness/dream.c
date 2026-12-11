/* Bolt PCHIE (C port) - the rest & dream functions: rest, sleep, dream, wake.
 * See dream.h for the doctrine. Pure C11; deterministic: no clocks, no ambient
 * randomness (the one stochastic element is the caller-seeded mulberry32 stream
 * inside a dream). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/dream.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- the seeded stream: mulberry32, the algorithm the dream record names ----
 * The 64-bit caller seed folds to the 32-bit stream state (high half XOR low
 * half); the fold is part of the recorded method, so a selection replays from
 * its record alone. */
typedef struct {
    uint32_t s;
} dream_rng;
static void dream_rng_seed(dream_rng *r, uint64_t seed) { r->s = (uint32_t)(seed ^ (seed >> 32)); }
static uint32_t dream_rng_next(dream_rng *r) {
    r->s += 0x6D2B79F5u;
    uint32_t z = r->s;
    z = (z ^ (z >> 15)) * (z | 1u);
    z ^= z + ((z ^ (z >> 7)) * (z | 61u));
    return z ^ (z >> 14);
}
static double dream_rng_unit(dream_rng *r) { return (double)dream_rng_next(r) / 4294967296.0; }

/* ---- the dreamer ---- */
typedef struct {
    bool set;
    char name[PCHIE_DREAM_MODEL_NAME_CAP];
    uint8_t digest[32];
} dream_model;

struct pchie_dreamer {
    int state; /* PCHIE_DREAM_STATE_* */
    pchie_hash_chain *journal;
    uint64_t sleep_seq;        /* sleeps begun; the current sleep's id while sleeping */
    uint64_t dream_seq;        /* dreams sealed; ids are issued from here */
    uint64_t current_sleep_id; /* valid while SLEEPING */
    uint64_t current_dream_id; /* the dream of the current sleep; valid when dreamt */
    bool dreamt;               /* a dream has occurred in the current sleep */
    /* The wake transaction: a WAKE seal that has landed whose completion
     * (the PONDER OWED citation, after a dreamt sleep) is still outstanding.
     * The pending fields are the operation's stable identity: the sleep it
     * wakes from and the dream it owes for. While a wake is pending, a retry
     * of pchie_dreamer_wake resumes THIS operation at the citation instead
     * of sealing WAKE a second time for the same waking. */
    bool wake_pending;
    uint64_t wake_pending_sleep_id;
    uint64_t wake_pending_dream_id; /* valid when wake_pending_dreamt */
    bool wake_pending_dreamt;
    dream_model models[PCHIE_DREAM_MAX_MODELS];
};

pchie_dreamer *pchie_dreamer_new(void) {
    pchie_dreamer *d = calloc(1, sizeof *d);
    if (d) d->state = PCHIE_DREAM_STATE_AWAKE;
    return d;
}
void pchie_dreamer_free(pchie_dreamer *d) { free(d); }
void pchie_dreamer_bind_journal(pchie_dreamer *d, pchie_hash_chain *chain) {
    if (d) d->journal = chain;
}
int pchie_dreamer_state(const pchie_dreamer *d) { return d ? d->state : -1; }

bool pchie_dreamer_set_model(pchie_dreamer *d, int slot, const char *name, const uint8_t digest[32], pchie_err *err) {
    if (!d || slot < 0 || slot >= PCHIE_DREAM_MAX_MODELS || !name || !*name ||
        strlen(name) >= PCHIE_DREAM_MODEL_NAME_CAP || !digest) {
        if (err) pchie_err_set(err, "dream: a model identity needs a valid slot, a name within its bounds and a digest");
        return false;
    }
    dream_model *m = &d->models[slot];
    memset(m, 0, sizeof *m);
    m->set = true;
    memcpy(m->name, name, strlen(name) + 1);
    memcpy(m->digest, digest, 32);
    return true;
}

/* Seal one record into the bound chain, if any. False when a chain is bound but
 * the seal failed: an act that cannot be journaled must not silently succeed
 * (the pillars module's rule, the avatar module's convention). */
static bool seal_record(pchie_dreamer *d, pchie_bytebuf *payload, pchie_err *err, const char *what) {
    if (!d->journal) return true;
    if (payload->oom) {
        if (err) pchie_err_set(err, "dream: out of memory building the %s record", what);
        return false;
    }
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, payload->p, payload->n};
    const char *cerr = NULL;
    if (!pchie_chain_append(d->journal, &r, &cerr)) {
        if (err) pchie_err_set(err, "dream: journal seal failed for %s: %s", what, cerr ? cerr : "unknown");
        return false;
    }
    return true;
}
static size_t journal_length_now(const pchie_dreamer *d) {
    return d->journal ? pchie_chain_length(d->journal) : 0;
}

/* ---- rest ---- */
bool pchie_dreamer_rest(pchie_dreamer *d, const pchie_rest_config *cfg, pchie_rest_result *out, pchie_err *err) {
    if (!d || !cfg || !out) {
        if (err) pchie_err_set(err, "rest: the dreamer, a config and a result are required");
        return false;
    }
    if (d->state != PCHIE_DREAM_STATE_AWAKE) {
        if (err) pchie_err_set(err, "rest: the system is not awake; rest begins from ordinary awareness only");
        return false;
    }
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EV_REST);
    pchie_bytes_put_u64be(&b, cfg->max_duration_ms);
    const bool ok = seal_record(d, &b, err, "rest");
    pchie_bytes_free(&b);
    if (!ok) return false;
    d->state = PCHIE_DREAM_STATE_RESTING;
    memset(out, 0, sizeof *out);
    out->max_duration_ms = cfg->max_duration_ms;
    out->journal_length = journal_length_now(d);
    return true;
}

/* ---- sleep ---- */
bool pchie_dreamer_sleep(pchie_dreamer *d, const pchie_sleep_config *cfg, pchie_sleep_result *out, pchie_err *err) {
    if (!d || !cfg || !out) {
        if (err) pchie_err_set(err, "sleep: the dreamer, a config and a result are required");
        return false;
    }
    if (d->state != PCHIE_DREAM_STATE_RESTING) {
        if (err) pchie_err_set(err, "sleep: the system is not resting; sleep is entered from rest");
        return false;
    }
    if (cfg->max_duration_ms == 0) {
        if (err) pchie_err_set(err, "sleep: sleep is a bounded state; a duration bound is required");
        return false;
    }
    const uint64_t sleep_id = d->sleep_seq + 1;
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EV_SLEEP);
    pchie_bytes_put_u64be(&b, sleep_id);
    pchie_bytes_put_u64be(&b, cfg->max_duration_ms);
    const bool ok = seal_record(d, &b, err, "sleep");
    pchie_bytes_free(&b);
    if (!ok) return false;
    d->sleep_seq = sleep_id;
    d->current_sleep_id = sleep_id;
    d->current_dream_id = 0;
    d->dreamt = false;
    d->state = PCHIE_DREAM_STATE_SLEEPING;
    memset(out, 0, sizeof *out);
    out->sleep_id = sleep_id;
    out->max_duration_ms = cfg->max_duration_ms;
    out->journal_length = journal_length_now(d);
    return true;
}

/* ---- the fragment selection (pure: snapshot + config + seed -> indices) ---- */
typedef struct {
    size_t pos;   /* position in the eligible pool */
    double key;   /* perturbed position (mode 3) */
} dream_candidate;
static int candidate_cmp(const void *a, const void *b) {
    const dream_candidate *ca = a, *cb = b;
    if (ca->key < cb->key) return -1;
    if (ca->key > cb->key) return 1;
    return ca->pos < cb->pos ? -1 : ca->pos > cb->pos ? 1 : 0;
}

/* Fill sel (journal indices, dream order) and *n_sel from the eligible pool,
 * and report the effective wanted count in *wanted_eff (mode 3's alpha jitter
 * moves it). elig holds snapshot positions of eligible fragments, ascending. */
static void select_fragments(const pchie_episodic_snapshot *history, const size_t *elig, size_t n_elig, int mode,
                             size_t wanted, double alpha, uint64_t seed, uint64_t *sel, size_t *n_sel,
                             size_t *wanted_eff) {
    *wanted_eff = wanted;
    size_t k = wanted < n_elig ? wanted : n_elig;
    if (mode == PCHIE_DREAM_MODE_CHRONOLOGICAL) {
        /* The most recent k eligible fragments, in chronological order. */
        for (size_t i = 0; i < k; ++i) sel[i] = history->fragments[elig[n_elig - k + i]].journal_index;
        *n_sel = k;
        return;
    }
    dream_rng rng;
    dream_rng_seed(&rng, seed);
    if (mode == PCHIE_DREAM_MODE_RANDOM_EXCITED) {
        /* Alpha first jitters the wanted count, then perturbs pool positions:
         * the web room's documented semantics, carried to the native layer. */
        const double jitter = floor(alpha * 6.0 * (2.0 * dream_rng_unit(&rng) - 1.0) + 0.5);
        long w = (long)wanted + (long)jitter;
        if (w < 1) w = 1;
        if (w > PCHIE_DREAM_MAX_FRAGMENTS) w = PCHIE_DREAM_MAX_FRAGMENTS;
        *wanted_eff = (size_t)w;
        k = (size_t)w < n_elig ? (size_t)w : n_elig;
        dream_candidate *cand = malloc(n_elig * sizeof *cand);
        if (!cand) { /* allocation failure: fall back to the chronological tail */
            for (size_t i = 0; i < k; ++i) sel[i] = history->fragments[elig[n_elig - k + i]].journal_index;
            *n_sel = k;
            return;
        }
        const double spread = alpha * 0.25 * (double)n_elig;
        for (size_t i = 0; i < n_elig; ++i) {
            cand[i].pos = i;
            cand[i].key = (double)i + (2.0 * dream_rng_unit(&rng) - 1.0) * spread;
        }
        qsort(cand, n_elig, sizeof *cand, candidate_cmp);
        for (size_t i = 0; i < k; ++i) sel[i] = history->fragments[elig[cand[i].pos]].journal_index;
        free(cand);
        *n_sel = k;
        return;
    }
    /* Mode 2: draw without replacement (partial Fisher-Yates over the pool). */
    size_t *pool = malloc(n_elig * sizeof *pool);
    if (!pool) {
        for (size_t i = 0; i < k; ++i) sel[i] = history->fragments[elig[n_elig - k + i]].journal_index;
        *n_sel = k;
        return;
    }
    for (size_t i = 0; i < n_elig; ++i) pool[i] = i;
    for (size_t i = 0; i < k; ++i) {
        const size_t j = i + (size_t)(dream_rng_next(&rng) % (uint32_t)(n_elig - i));
        const size_t tmp = pool[i];
        pool[i] = pool[j];
        pool[j] = tmp;
    }
    for (size_t i = 0; i < k; ++i) sel[i] = history->fragments[elig[pool[i]]].journal_index;
    free(pool);
    *n_sel = k;
}

/* ---- dream ---- */
bool pchie_dreamer_dream(pchie_dreamer *d, const pchie_episodic_snapshot *history, const pchie_dream_config *cfg,
                         uint64_t seed, pchie_dream_result *out, pchie_err *err) {
    if (!d || !history || !cfg || !out) {
        if (err) pchie_err_set(err, "dream: the dreamer, a snapshot, a config and a result are required");
        return false;
    }
    if (d->state != PCHIE_DREAM_STATE_SLEEPING) {
        if (err) pchie_err_set(err, "dream: the system is not sleeping; dreams occur inside a sleep interval only");
        return false;
    }
    if (d->dreamt) {
        if (err) pchie_err_set(err, "dream: this sleep has already dreamed; one bounded dream cycle per sleep interval");
        return false;
    }
    if (cfg->mode == PCHIE_DREAM_MODE_REST_ONLY) {
        if (err) pchie_err_set(err, "dream: DREAM-00 is rest without dream inference; no dream is made");
        return false;
    }
    if (cfg->mode < PCHIE_DREAM_MODE_CHRONOLOGICAL || cfg->mode > PCHIE_DREAM_MODE_RANDOM_EXCITED) {
        if (err) pchie_err_set(err, "dream: unknown dream mode %d", cfg->mode);
        return false;
    }
    if (!(cfg->alpha >= 0.0) || cfg->alpha > 1000.0) {
        if (err) pchie_err_set(err, "dream: the excitation coefficient must be a finite value in [0, 1000]");
        return false;
    }
    if (cfg->hemisphere_policy < PCHIE_DREAM_HEMI_METACOGNATE || cfg->hemisphere_policy > PCHIE_DREAM_HEMI_RIGHT) {
        if (err) pchie_err_set(err, "dream: unknown hemisphere policy %d", cfg->hemisphere_policy);
        return false;
    }
    if (!history->fragments || history->count == 0 || history->journal_length == 0) {
        if (err) pchie_err_set(err, "dream: the snapshot is empty; there is nothing to dream from");
        return false;
    }
    for (size_t i = 0; i < history->count; ++i) {
        if (history->fragments[i].journal_index >= history->journal_length ||
            (i && history->fragments[i].journal_index <= history->fragments[i - 1].journal_index)) {
            if (err)
                pchie_err_set(err, "dream: the snapshot's fragments must be in strictly ascending journal order, "
                                   "inside the journal it describes");
            return false;
        }
    }
    if (d->journal) {
        /* The snapshot must describe the bound journal exactly, or the dream
         * would recombine a history the journal does not hold. */
        if (pchie_chain_length(d->journal) != history->journal_length) {
            if (err) pchie_err_set(err, "dream: the snapshot does not describe the bound journal (length differs)");
            return false;
        }
        if (pchie_chain_head_bytes(d->journal) == 32) {
            uint8_t head[32];
            pchie_chain_head(d->journal, head);
            if (memcmp(head, history->journal_head, 32) != 0) {
                if (err) pchie_err_set(err, "dream: the snapshot does not describe the bound journal (head differs)");
                return false;
            }
        }
    }
    /* Eligibility: inside the window, under the fragment length ceiling. */
    size_t *elig = malloc(history->count * sizeof *elig);
    if (!elig) {
        if (err) pchie_err_set(err, "dream: out of memory");
        return false;
    }
    size_t n_elig = 0;
    const uint64_t window_floor =
        cfg->window == 0 || cfg->window >= history->journal_length ? 0 : (uint64_t)history->journal_length - cfg->window;
    for (size_t i = 0; i < history->count; ++i) {
        const pchie_episodic_fragment *f = &history->fragments[i];
        if (f->journal_index < window_floor) continue;
        if (cfg->max_fragment_len && f->payload_len > cfg->max_fragment_len) continue;
        elig[n_elig++] = i;
    }
    if (n_elig == 0) {
        free(elig);
        if (err) pchie_err_set(err, "dream: no eligible fragments in the window; the dream is refused, not invented");
        return false;
    }
    size_t wanted = cfg->fragment_count ? cfg->fragment_count : PCHIE_DREAM_DEFAULT_FRAGMENTS;
    if (wanted > PCHIE_DREAM_MAX_FRAGMENTS) wanted = PCHIE_DREAM_MAX_FRAGMENTS;
    uint64_t sel[PCHIE_DREAM_MAX_FRAGMENTS];
    size_t n_sel = 0, wanted_eff = wanted;
    select_fragments(history, elig, n_elig, cfg->mode, wanted, cfg->alpha, seed, sel, &n_sel, &wanted_eff);
    free(elig);
    const uint32_t alpha_milli = (uint32_t)(cfg->alpha * 1000.0 + 0.5);
    const uint64_t dream_id = d->dream_seq + 1;
    /* The DREAM seal: metadata only (see dream.h for the layout). The fragments
     * themselves are cited by journal index; their contents are never copied,
     * and the journal is never written by the selection above. */
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EV_DREAM);
    pchie_bytes_put_u64be(&b, dream_id);
    pchie_bytes_put_u64be(&b, d->current_sleep_id);
    pchie_bytes_put_u8(&b, (uint8_t)cfg->mode);
    pchie_bytes_put_lp(&b, PCHIE_DREAM_RNG_NAME);
    pchie_bytes_put_u64be(&b, seed);
    pchie_bytes_put_u64be(&b, (uint64_t)cfg->window);
    pchie_bytes_put_u64be(&b, (uint64_t)history->journal_length);
    pchie_bytes_put(&b, history->journal_head, 32);
    pchie_bytes_put_u32be(&b, alpha_milli);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EXC_VERSION);
    size_t n_models = 0;
    for (int s = 0; s < PCHIE_DREAM_MAX_MODELS; ++s)
        if (d->models[s].set) ++n_models;
    pchie_bytes_put_u8(&b, (uint8_t)n_models);
    for (int s = 0; s < PCHIE_DREAM_MAX_MODELS; ++s)
        if (d->models[s].set) {
            pchie_bytes_put_lp(&b, d->models[s].name);
            pchie_bytes_put(&b, d->models[s].digest, 32);
        }
    /* fragment count as u16be, written by hand (chain.h has no u16 put) */
    {
        uint8_t n16[2] = {(uint8_t)(n_sel >> 8), (uint8_t)n_sel};
        pchie_bytes_put(&b, n16, 2);
    }
    for (size_t i = 0; i < n_sel; ++i) pchie_bytes_put_u64be(&b, sel[i]);
    pchie_bytes_put_u64be(&b, 0); /* generated tokens: none at this layer */
    pchie_bytes_put_u64be(&b, 0); /* duration ms: no clock at this layer */
    const int termination = n_sel < wanted_eff ? PCHIE_DREAM_TERM_BUDGET : PCHIE_DREAM_TERM_COMPLETED;
    pchie_bytes_put_u8(&b, (uint8_t)termination);
    /* The layout-2 derivation extension (PCHIE_DREAM_EXT_BYTES): the
     * derivation inputs layout 1 never recorded, so a verifier can replay
     * this dream's derivation from the journal alone (finding F-1, GZ-08).
     * The wanted count is the one applied above... after the 0-default
     * and the MAX_FRAGMENTS clamp, before any mode-3 alpha jitter... and
     * the window floor is the absolute journal index eligibility used. */
    pchie_bytes_put_u8(&b, PCHIE_DREAM_LAYOUT_VERSION);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_DERIVATION_VERSION);
    pchie_bytes_put_u64be(&b, (uint64_t)cfg->max_fragment_len);
    pchie_bytes_put_u64be(&b, (uint64_t)wanted);
    pchie_bytes_put_u64be(&b, window_floor);
    d->state = PCHIE_DREAM_STATE_DREAMING; /* the pass through dreaming, inside this call */
    const bool ok = seal_record(d, &b, err, "dream");
    pchie_bytes_free(&b);
    d->state = PCHIE_DREAM_STATE_SLEEPING;
    if (!ok) return false;
    d->dream_seq = dream_id;
    d->current_dream_id = dream_id;
    d->dreamt = true;
    memset(out, 0, sizeof *out);
    out->dream_id = dream_id;
    out->sleep_id = d->current_sleep_id;
    out->mode = cfg->mode;
    out->seed = seed;
    out->alpha = (double)alpha_milli / 1000.0;
    out->window = cfg->window;
    out->eligible = n_elig;
    out->n_fragments = n_sel;
    for (size_t i = 0; i < n_sel; ++i) out->fragment_index[i] = sel[i];
    out->generated_tokens = 0;
    out->termination = termination;
    out->hemisphere_policy = cfg->hemisphere_policy;
    out->journal_length = journal_length_now(d);
    return true;
}

/* ---- wake ---- */
bool pchie_dreamer_wake(pchie_dreamer *d, pchie_wake_result *out, pchie_err *err) {
    if (!d || !out) {
        if (err) pchie_err_set(err, "wake: the dreamer and a result are required");
        return false;
    }
    if (d->state != PCHIE_DREAM_STATE_RESTING && d->state != PCHIE_DREAM_STATE_SLEEPING) {
        if (err) pchie_err_set(err, "wake: the system is not resting or sleeping; there is nothing to wake from");
        return false;
    }
    const bool from_sleep = d->state == PCHIE_DREAM_STATE_SLEEPING;
    const uint64_t sleep_id = from_sleep ? d->current_sleep_id : 0;
    const bool dreamt = from_sleep && d->dreamt;
    const uint64_t dream_id = dreamt ? d->current_dream_id : 0;
    if (d->wake_pending) {
        /* A previous attempt sealed WAKE and failed afterwards. This call is
         * that same operation resuming, identified by the sleep (and dream)
         * it belongs to: fall through to the outstanding citation without
         * sealing WAKE again. A pending wake for a different sleep cannot
         * occur through this API (the state does not move while one is
         * outstanding), but the identity is checked rather than assumed. */
        if (d->wake_pending_sleep_id != sleep_id || d->wake_pending_dreamt != dreamt ||
            (dreamt && d->wake_pending_dream_id != dream_id)) {
            if (err)
                pchie_err_set(err, "wake: a wake is already pending for a different sleep; complete it before "
                                   "waking again");
            return false;
        }
    } else {
        pchie_bytebuf b;
        pchie_bytes_init(&b);
        pchie_bytes_put_u8(&b, PCHIE_DREAM_EV_WAKE);
        pchie_bytes_put_u64be(&b, sleep_id);
        pchie_bytes_put_u8(&b, dreamt ? 1 : 0);
        const bool ok = seal_record(d, &b, err, "wake");
        pchie_bytes_free(&b);
        if (!ok) return false;
        /* The WAKE seal has landed: from here the wake is a pending
         * transaction, durable in the journal as the WAKE record itself
         * (sleep id, dreamt flag) and held here by its identity, until the
         * citation below completes it. */
        d->wake_pending = true;
        d->wake_pending_sleep_id = sleep_id;
        d->wake_pending_dream_id = dream_id;
        d->wake_pending_dreamt = dreamt;
    }
    if (dreamt) {
        /* JD's amendment: the wake-ponder citation, sealed at the wake,
         * classified PONDER, citing the dream. ponder() itself is not a
         * native operation yet; this record is the honest debt, and the
         * header names it as such. If this seal fails the wake is reported
         * failed and the state unmutated; the pending transaction above is
         * what a retry resumes, so the retry completes the citation without
         * sealing WAKE again. */
        pchie_bytebuf c;
        pchie_bytes_init(&c);
        pchie_bytes_put_u8(&c, PCHIE_DREAM_EV_PONDER_OWED);
        pchie_bytes_put_u64be(&c, dream_id);
        pchie_bytes_put_u64be(&c, sleep_id);
        const bool ok = seal_record(d, &c, err, "wake-ponder citation");
        pchie_bytes_free(&c);
        if (!ok) {
            if (err)
                pchie_err_set(err, "wake: the WAKE seal landed but the wake-ponder citation failed to seal; the "
                                   "wake is pending and a retry will complete the citation");
            return false;
        }
    }
    d->wake_pending = false;
    d->state = PCHIE_DREAM_STATE_AWAKE;
    d->current_sleep_id = 0;
    d->current_dream_id = 0;
    d->dreamt = false;
    memset(out, 0, sizeof *out);
    out->sleep_id = sleep_id;
    out->dreamt = dreamt;
    out->ponder_owed = dreamt;
    out->dream_id = dream_id;
    out->journal_length = journal_length_now(d);
    return true;
}

/* ---- the named non-path ---- */
bool pchie_dream_attempt_action(const pchie_dream_result *dream, const char *action, pchie_err *err) {
    (void)dream;
    (void)action;
    if (err)
        pchie_err_set(err, "dream: a dream cannot act; its output is observational only and reaches the world, if "
                           "at all, through the waking mind's ordinary operations");
    return false;
}
