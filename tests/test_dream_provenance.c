/* Dream provenance acceptance battery (Disposition B12, Dec 11, 2026).
 *
 * Gate 7 of Gizmo's Dec 9 acceptance list (dream provenance) was
 * NOT-EXPRESSIBLE at the old bolt pin: the pinned harness contained no dream
 * code at all, and the battery was a scaffold that named the missing surface.
 * The Dec 10-11 synchronization carried the dream module into bolt main
 * (77e6621); the scaffold's precondition inverted to FAIL, asking for this
 * battery. The Dec 9 verdict stands as history (Disposition B14); everything
 * below is a new execution against bolt's dream module as it now stands.
 *
 * THE PROPERTY. A dream's provenance, as the module seals it (dream.h, the
 * event 29 layout), is: the dream id and sleep id; the snapshot anchor (the
 * source journal's length L and its hash-chain head H at dream time); the
 * derivation recipe (mode, RNG name, seed, window, alpha, excitation
 * version); the registered model identities; and the derivation's output,
 * the selected fragment journal indices in dream order. WAKE (30) carries
 * (sleep id, dreamt); PONDER OWED (31) cites (dream id, sleep id). Every
 * record is sealed into the journal's hash chain.
 *
 * This battery audits a journal ALONE: an array of records plus the final
 * head, captured through a chain observer, after the dreamer has been freed
 * and the chain destroyed. No in-memory state is trusted. For every DREAM
 * record R at journal index i the audit requires:
 *   P5 chain integrity (global, first): the whole journal replays under
 *      pchie_chain_verify to its stated head.
 *   P1 anchoring: R's cited L equals i, and the prefix J[0..L) replays to
 *      exactly R's sealed H. The dream derives from the journal state it
 *      cites, not another one.
 *   P2 reference validity: every fragment index R cites is < L and at or
 *      above the window floor implied by R's sealed window.
 *   P3 derivation fidelity: re-running the recorded selection method over
 *      the prefix's fragment payload lengths reproduces R's cited indices
 *      exactly, in order, and R's termination byte agrees with the
 *      re-derived fill state. The seal does not carry max_fragment_len, so
 *      P3 is fully checkable exactly for ceiling-free dreams; the battery
 *      checks it there, and for a ceiling-filtered dream verifies the
 *      derivation against the ceiling the test itself applied (knowledge
 *      the journal alone does not carry: finding F-1 in the crew report).
 *   P4 citation integrity: each DREAM's sleep id names an earlier SLEEP
 *      record; dream ids are issued 1,2,3,... in journal order; each PONDER
 *      OWED cites a (dream id, sleep id) an earlier DREAM record carries,
 *      with a WAKE for that sleep (dreamt=1) between the DREAM and the
 *      citation; exactly one citation per dream; every dreamt WAKE whose
 *      sleep held a dream is followed by its citation.
 *
 * REFUSALS. The same audit must refuse: a chain broken anywhere (P5; the
 * chain verifier does not localize a divergence, so the audit separates
 * damage inside a dream's cited prefix, which also breaks P1, from damage
 * after it, which fails P5 alone); a genuine DREAM record transplanted into a
 * different journal of the same length (P1: re-pointed provenance); a
 * hand-built DREAM record with the true anchor but a swapped selection
 * (P3) or an index cited from outside its sealed window (P2); a DREAM
 * record with its snapshot head zeroed (P1), one truncated mid-layout
 * (unparseable), and one citing zero fragments (P2); a PONDER OWED citing
 * a nonexistent dream, a real dream under the wrong sleep, and a WAKE
 * claiming a dream its sleep never held (P4).
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _GNU_SOURCE
#include "pchie_c/dream.h"
#include "pchie_c/sha256.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[DPROV] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ================= journal capture (observer) ================= */
#define MAX_RECS 160
#define MAX_PAY 512
typedef struct {
    size_t n;
    uint32_t kind[MAX_RECS];
    size_t len[MAX_RECS];
    uint8_t payload[MAX_RECS][MAX_PAY];
} journal_log;

static void observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    journal_log *log = ctx;
    if (!r || log->n >= MAX_RECS) return;
    const size_t n = r->payload_len < MAX_PAY ? r->payload_len : MAX_PAY;
    memcpy(log->payload[log->n], r->payload, n);
    log->len[log->n] = r->payload_len;
    log->kind[log->n] = r->kind;
    ++log->n;
}

static void append_raw(pchie_hash_chain *chain, const uint8_t *payload, size_t len) {
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, payload, len};
    const char *err = NULL;
    if (!pchie_chain_append(chain, &r, &err)) {
        printf("[DPROV] setup append failed: %s\n", err ? err : "?");
        ++g_fail;
    }
}

static void append_experience(pchie_hash_chain *chain, uint8_t code, size_t payload_len, uint8_t filler) {
    uint8_t buf[MAX_PAY];
    memset(buf, filler, sizeof buf);
    buf[0] = code;
    append_raw(chain, buf, payload_len);
}

/* ================= big-endian readers ================= */
static uint64_t rd_u64be(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    return v;
}
static uint32_t rd_u32be(const uint8_t *p) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = (v << 8) | p[i];
    return v;
}

/* ================= the selection method, re-derived =================
 * The method dream.h documents and dream.c implements, ported here so the
 * audit replays a dream's derivation from its sealed record alone: the
 * mulberry32 stream (64-bit seed folded high-XOR-low), mode 1 chronological
 * tail, mode 2 partial Fisher-Yates draw without replacement, mode 3 alpha
 * jitter then per-candidate position perturbation and a (key, pos) sort. */
typedef struct { uint32_t s; } audit_rng;
static void audit_rng_seed(audit_rng *r, uint64_t seed) { r->s = (uint32_t)(seed ^ (seed >> 32)); }
static uint32_t audit_rng_next(audit_rng *r) {
    r->s += 0x6D2B79F5u;
    uint32_t z = r->s;
    z = (z ^ (z >> 15)) * (z | 1u);
    z ^= z + ((z ^ (z >> 7)) * (z | 61u));
    return z ^ (z >> 14);
}
static double audit_rng_unit(audit_rng *r) { return (double)audit_rng_next(r) / 4294967296.0; }

typedef struct { size_t pos; double key; } audit_cand;
static int audit_cand_cmp(const void *a, const void *b) {
    const audit_cand *ca = a, *cb = b;
    if (ca->key < cb->key) return -1;
    if (ca->key > cb->key) return 1;
    return ca->pos < cb->pos ? -1 : ca->pos > cb->pos ? 1 : 0;
}

/* Re-derive a selection. frag_index/frag_len describe the snapshot (journal
 * order); the eligible pool is the entries at or above the window floor and
 * at or under len_ceiling (0 = no ceiling). For modes 1 and 2, wanted is
 * the number of draws to reproduce (the audit passes the sealed count: the
 * first k draws of the method do not depend on a larger wanted). For mode 3
 * the full perturbed order is wanted-independent; mode3_order returns the
 * whole order and the caller compares its first n entries. */
static void rederive(const uint64_t *frag_index, const uint32_t *frag_len, size_t n_frag, uint64_t journal_length,
                     uint64_t window, uint32_t len_ceiling, int mode, double alpha, uint64_t seed, size_t wanted,
                     uint64_t *sel_out, size_t *n_sel_out, size_t *n_elig_out) {
    const uint64_t floor_ = (window == 0 || window >= journal_length) ? 0 : journal_length - window;
    size_t elig[MAX_RECS];
    size_t n_elig = 0;
    for (size_t i = 0; i < n_frag; ++i) {
        if (frag_index[i] < floor_) continue;
        if (len_ceiling && frag_len[i] > len_ceiling) continue;
        elig[n_elig++] = i;
    }
    *n_elig_out = n_elig;
    size_t k = wanted < n_elig ? wanted : n_elig;
    if (mode == PCHIE_DREAM_MODE_CHRONOLOGICAL) {
        for (size_t i = 0; i < k; ++i) sel_out[i] = frag_index[elig[n_elig - k + i]];
        *n_sel_out = k;
        return;
    }
    audit_rng rng;
    audit_rng_seed(&rng, seed);
    if (mode == PCHIE_DREAM_MODE_RANDOM_EXCITED) {
        (void)audit_rng_unit(&rng); /* the alpha jitter draw comes first; the order does not need its value */
        audit_cand cand[MAX_RECS];
        const double spread = alpha * 0.25 * (double)n_elig;
        for (size_t i = 0; i < n_elig; ++i) {
            cand[i].pos = i;
            cand[i].key = (double)i + (2.0 * audit_rng_unit(&rng) - 1.0) * spread;
        }
        qsort(cand, n_elig, sizeof *cand, audit_cand_cmp);
        for (size_t i = 0; i < n_elig; ++i) sel_out[i] = frag_index[elig[cand[i].pos]];
        *n_sel_out = n_elig; /* the full order; caller compares the sealed prefix */
        return;
    }
    /* mode 2 */
    size_t pool[MAX_RECS];
    for (size_t i = 0; i < n_elig; ++i) pool[i] = i;
    for (size_t i = 0; i < k; ++i) {
        const size_t j = i + (size_t)(audit_rng_next(&rng) % (uint32_t)(n_elig - i));
        const size_t tmp = pool[i];
        pool[i] = pool[j];
        pool[j] = tmp;
    }
    for (size_t i = 0; i < k; ++i) sel_out[i] = frag_index[elig[pool[i]]];
    *n_sel_out = k;
}

/* ================= DREAM record parsing ================= */
typedef struct {
    uint64_t dream_id, sleep_id;
    int mode;
    char rng_name[32];
    uint64_t seed, window, snap_len;
    uint8_t snap_head[32];
    uint32_t alpha_milli;
    int exc_version;
    int n_models;
    char model_name[PCHIE_DREAM_MAX_MODELS][PCHIE_DREAM_MODEL_NAME_CAP];
    uint8_t model_digest[PCHIE_DREAM_MAX_MODELS][32];
    size_t n_frag;
    uint64_t frag[PCHIE_DREAM_MAX_FRAGMENTS];
    uint64_t generated, duration;
    int termination;
} dream_rec;

/* Parse a DREAM payload per dream.h's documented layout. False when the
 * payload is not a well-formed DREAM record: no provenance to audit. */
static bool parse_dream(const uint8_t *pl, size_t len, dream_rec *out) {
    memset(out, 0, sizeof *out);
    size_t pos = 0;
    if (len < 1 || pl[0] != PCHIE_DREAM_EV_DREAM) return false;
    pos = 1;
    if (len - pos < 17) return false;
    out->dream_id = rd_u64be(pl + pos); pos += 8;
    out->sleep_id = rd_u64be(pl + pos); pos += 8;
    out->mode = pl[pos++];
    if (len - pos < 4) return false;
    const uint32_t rl = rd_u32be(pl + pos); pos += 4;
    if (rl >= sizeof out->rng_name || len - pos < rl) return false;
    memcpy(out->rng_name, pl + pos, rl);
    out->rng_name[rl] = 0;
    pos += rl;
    if (len - pos < 8 + 8 + 8 + 32 + 4 + 1 + 1) return false;
    out->seed = rd_u64be(pl + pos); pos += 8;
    out->window = rd_u64be(pl + pos); pos += 8;
    out->snap_len = rd_u64be(pl + pos); pos += 8;
    memcpy(out->snap_head, pl + pos, 32); pos += 32;
    out->alpha_milli = rd_u32be(pl + pos); pos += 4;
    out->exc_version = pl[pos++];
    const unsigned nm = pl[pos++];
    if (nm > PCHIE_DREAM_MAX_MODELS) return false;
    out->n_models = (int)nm;
    for (unsigned m = 0; m < nm; ++m) {
        if (len - pos < 4) return false;
        const uint32_t nl = rd_u32be(pl + pos); pos += 4;
        if (nl >= PCHIE_DREAM_MODEL_NAME_CAP || len - pos < nl + 32) return false;
        memcpy(out->model_name[m], pl + pos, nl);
        out->model_name[m][nl] = 0;
        pos += nl;
        memcpy(out->model_digest[m], pl + pos, 32);
        pos += 32;
    }
    if (len - pos < 2) return false;
    const unsigned nf = ((unsigned)pl[pos] << 8) | pl[pos + 1];
    pos += 2;
    if (nf > PCHIE_DREAM_MAX_FRAGMENTS || len - pos < (size_t)nf * 8 + 8 + 8 + 1) return false;
    out->n_frag = nf;
    for (unsigned i = 0; i < nf; ++i) { out->frag[i] = rd_u64be(pl + pos); pos += 8; }
    out->generated = rd_u64be(pl + pos); pos += 8;
    out->duration = rd_u64be(pl + pos); pos += 8;
    out->termination = pl[pos++];
    return pos == len;
}

/* ================= the journal-alone audit ================= */
typedef struct {
    int p1, p2, p3, p4, p5;   /* failure counts per tier */
    int unparseable;          /* DREAM-coded records that do not parse */
    int n_dreams, n_citations;
} audit_result;

static void audit_run(const journal_log *log, const uint8_t final_head[32], audit_result *res) {
    memset(res, 0, sizeof *res);
    pchie_chain_record recs[MAX_RECS];
    for (size_t i = 0; i < log->n; ++i) {
        recs[i].kind = log->kind[i];
        recs[i].payload = log->payload[i];
        recs[i].payload_len = log->len[i];
    }
    pchie_hash_chain scratch;
    pchie_chain_init_sha256(&scratch);

    /* P5: the whole journal replays to its stated head. */
    const pchie_chain_verify_result whole = pchie_chain_verify(&scratch, recs, log->n, final_head, 32);
    if (!whole.ok) ++res->p5;

    /* Index the cycle's records. */
    bool sleep_seen[256];
    memset(sleep_seen, 0, sizeof sleep_seen);
    dream_rec dreams[MAX_RECS];
    size_t dream_at[MAX_RECS];
    int n_dream_recs = 0;
    /* citation bookkeeping */
    uint64_t cited_dream[MAX_RECS];
    int n_cited = 0;
    /* wakes: (index, sleep id, dreamt) */
    uint64_t wake_sleep[MAX_RECS];
    int wake_dreamt[MAX_RECS];
    size_t wake_at[MAX_RECS];
    int n_wakes = 0;

    for (size_t i = 0; i < log->n; ++i) {
        if (log->len[i] < 1 || log->kind[i] != PCHIE_REC_CUSTOM) continue;
        const uint8_t code = log->payload[i][0];
        if (code == PCHIE_DREAM_EV_SLEEP && log->len[i] >= 9) {
            const uint64_t sid = rd_u64be(log->payload[i] + 1);
            if (sid < 256) sleep_seen[sid] = true;
        } else if (code == PCHIE_DREAM_EV_WAKE && log->len[i] >= 10) {
            wake_sleep[n_wakes] = rd_u64be(log->payload[i] + 1);
            wake_dreamt[n_wakes] = log->payload[i][9] ? 1 : 0;
            wake_at[n_wakes] = i;
            ++n_wakes;
        } else if (code == PCHIE_DREAM_EV_DREAM) {
            dream_rec *dr = &dreams[n_dream_recs];
            if (!parse_dream(log->payload[i], log->len[i], dr)) {
                ++res->unparseable;
                continue;
            }
            dream_at[n_dream_recs] = i;
            ++n_dream_recs;
            res->n_dreams = n_dream_recs;

            /* P1: the cited length is the record's own index, and the
             * prefix replays to the cited head. */
            if (dr->snap_len != (uint64_t)i) ++res->p1;
            else {
                const pchie_chain_verify_result pre =
                    pchie_chain_verify(&scratch, recs, (size_t)dr->snap_len, dr->snap_head, 32);
                if (!pre.ok) ++res->p1;
            }
            /* P4 (dream side): the sleep exists earlier; ids are sequential. */
            if (!(dr->sleep_id < 256 && sleep_seen[dr->sleep_id])) ++res->p4;
            if (dr->dream_id != (uint64_t)n_dream_recs) ++res->p4;

            /* P2: cited fragments are real records inside the sealed window. */
            if (dr->n_frag == 0) ++res->p2;
            const uint64_t floor_ =
                (dr->window == 0 || dr->window >= dr->snap_len) ? 0 : dr->snap_len - dr->window;
            for (size_t f = 0; f < dr->n_frag; ++f)
                if (dr->frag[f] >= dr->snap_len || dr->frag[f] < floor_) ++res->p2;

            /* P3: re-derive the selection from the record alone (ceiling-free
             * form; the ceiling case is exercised separately by the battery). */
            if (dr->snap_len <= log->n && dr->n_frag > 0) {
                uint64_t fidx[MAX_RECS];
                uint32_t flen[MAX_RECS];
                for (size_t j = 0; j < dr->snap_len; ++j) {
                    fidx[j] = j;
                    flen[j] = (uint32_t)log->len[j];
                }
                uint64_t sel[MAX_RECS];
                size_t n_sel = 0, n_elig = 0;
                const double alpha = (double)dr->alpha_milli / 1000.0;
                rederive(fidx, flen, (size_t)dr->snap_len, dr->snap_len, dr->window, 0, dr->mode, alpha,
                         dr->seed, dr->n_frag, sel, &n_sel, &n_elig);
                bool match;
                if (dr->mode == PCHIE_DREAM_MODE_RANDOM_EXCITED) {
                    match = n_sel >= dr->n_frag;
                    for (size_t f = 0; match && f < dr->n_frag; ++f) match = sel[f] == dr->frag[f];
                    /* termination consistency for the excited mode */
                    if (dr->termination == PCHIE_DREAM_TERM_BUDGET && dr->n_frag != n_elig) match = false;
                    if (dr->n_frag < n_elig && dr->termination != PCHIE_DREAM_TERM_COMPLETED) match = false;
                } else {
                    match = n_sel == dr->n_frag;
                    for (size_t f = 0; match && f < dr->n_frag; ++f) match = sel[f] == dr->frag[f];
                    if (dr->termination == PCHIE_DREAM_TERM_BUDGET && dr->n_frag != n_elig) match = false;
                    if (dr->termination == PCHIE_DREAM_TERM_COMPLETED && dr->n_frag == n_elig &&
                        dr->n_frag == 0)
                        match = false;
                }
                if (!match) ++res->p3;
            }
        }
    }

    /* P4 (citation side): every PONDER OWED resolves to an earlier dream,
     * across a dreamt WAKE for its sleep; one citation per dream; every
     * dreamt WAKE whose sleep held a dream is eventually cited. */
    for (size_t i = 0; i < log->n; ++i) {
        if (log->len[i] < 17 || log->kind[i] != PCHIE_REC_CUSTOM) continue;
        if (log->payload[i][0] != PCHIE_DREAM_EV_PONDER_OWED) continue;
        ++res->n_citations;
        const uint64_t did = rd_u64be(log->payload[i] + 1);
        const uint64_t sid = rd_u64be(log->payload[i] + 9);
        int dpos = -1;
        for (int d = 0; d < n_dream_recs; ++d)
            if (dreams[d].dream_id == did && dreams[d].sleep_id == sid && dream_at[d] < i) dpos = d;
        if (dpos < 0) { ++res->p4; continue; }
        bool wake_between = false;
        for (int w = 0; w < n_wakes; ++w)
            if (wake_at[w] > dream_at[dpos] && wake_at[w] < i && wake_sleep[w] == sid && wake_dreamt[w])
                wake_between = true;
        if (!wake_between) ++res->p4;
        bool dup = false;
        for (int c = 0; c < n_cited; ++c)
            if (cited_dream[c] == did) dup = true;
        if (dup) ++res->p4;
        cited_dream[n_cited++] = did;
    }
    for (int w = 0; w < n_wakes; ++w) {
        if (!wake_dreamt[w]) continue;
        /* a dreamt WAKE claims its sleep held a dream: one must exist */
        bool has_dream = false, has_citation = false;
        for (int d = 0; d < n_dream_recs; ++d)
            if (dreams[d].sleep_id == wake_sleep[w] && dream_at[d] < wake_at[w]) {
                has_dream = true;
                for (int c = 0; c < n_cited; ++c)
                    if (cited_dream[c] == dreams[d].dream_id) has_citation = true;
            }
        if (!has_dream || !has_citation) ++res->p4;
    }
    pchie_chain_destroy(&scratch);
}

static bool audit_clean(const audit_result *r) {
    return r->p1 == 0 && r->p2 == 0 && r->p3 == 0 && r->p4 == 0 && r->p5 == 0 && r->unparseable == 0;
}

/* ================= scenario construction ================= */
typedef struct {
    pchie_hash_chain chain;
    journal_log log;
    pchie_dreamer *dreamer;
    pchie_episodic_fragment frags[MAX_RECS];
    pchie_episodic_snapshot snap;
} scenario;

static void scen_init(scenario *s) {
    memset(s, 0, sizeof *s);
    pchie_chain_init_sha256(&s->chain);
    s->chain.observer = observe;
    s->chain.observer_ctx = &s->log;
    s->dreamer = pchie_dreamer_new();
    pchie_dreamer_bind_journal(s->dreamer, &s->chain);
}
static void scen_snapshot(scenario *s) {
    for (size_t i = 0; i < s->log.n; ++i) {
        s->frags[i].journal_index = i;
        s->frags[i].payload_len = (uint32_t)s->log.len[i];
    }
    s->snap.fragments = s->frags;
    s->snap.count = s->log.n;
    s->snap.journal_length = pchie_chain_length(&s->chain);
    pchie_chain_head(&s->chain, s->snap.journal_head);
}
static void scen_free(scenario *s) {
    pchie_dreamer_free(s->dreamer);
    pchie_chain_destroy(&s->chain);
}

static pchie_dream_config cfg_for(int mode) {
    pchie_dream_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.mode = mode;
    cfg.window = 0;
    cfg.fragment_count = 4;
    cfg.max_fragment_len = 0;
    cfg.alpha = 0.35;
    cfg.max_generated_tokens = 512;
    cfg.max_duration_ms = 30000;
    cfg.hemisphere_policy = PCHIE_DREAM_HEMI_BOTH;
    return cfg;
}

static const size_t EXP_LENS[10] = {6, 12, 40, 9, 22, 17, 33, 8, 27, 14};
static void scen_experience(scenario *s, int n, uint8_t filler) {
    for (int i = 0; i < n; ++i) append_experience(&s->chain, (uint8_t)(40 + i), EXP_LENS[i % 10], filler);
}

/* Run one full dreamt cycle: rest, sleep, dream(cfg, seed), wake. */
static bool scen_cycle(scenario *s, const pchie_dream_config *cfg, uint64_t seed, pchie_dream_result *dres) {
    pchie_err err;
    const pchie_rest_config rest_cfg = {60000};
    const pchie_sleep_config sleep_cfg = {8 * 60 * 1000};
    pchie_rest_result rres;
    pchie_sleep_result sres;
    pchie_wake_result wres;
    if (!pchie_dreamer_rest(s->dreamer, &rest_cfg, &rres, &err)) return false;
    if (!pchie_dreamer_sleep(s->dreamer, &sleep_cfg, &sres, &err)) return false;
    scen_snapshot(s);
    if (!pchie_dreamer_dream(s->dreamer, &s->snap, cfg, seed, dres, &err)) return false;
    if (!pchie_dreamer_wake(s->dreamer, &wres, &err)) return false;
    return wres.ponder_owed;
}

/* Craft a DREAM payload by hand (the forger's tool): same layout the module
 * seals, with the fields the caller chooses. */
static size_t craft_dream(uint8_t *out, uint64_t dream_id, uint64_t sleep_id, int mode, uint64_t seed,
                          uint64_t window, uint64_t snap_len, const uint8_t snap_head[32], uint32_t alpha_milli,
                          const uint64_t *frags, size_t n_frag, int termination) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EV_DREAM);
    pchie_bytes_put_u64be(&b, dream_id);
    pchie_bytes_put_u64be(&b, sleep_id);
    pchie_bytes_put_u8(&b, (uint8_t)mode);
    pchie_bytes_put_lp(&b, PCHIE_DREAM_RNG_NAME);
    pchie_bytes_put_u64be(&b, seed);
    pchie_bytes_put_u64be(&b, window);
    pchie_bytes_put_u64be(&b, snap_len);
    pchie_bytes_put(&b, snap_head, 32);
    pchie_bytes_put_u32be(&b, alpha_milli);
    pchie_bytes_put_u8(&b, PCHIE_DREAM_EXC_VERSION);
    pchie_bytes_put_u8(&b, 0); /* no models */
    {
        uint8_t n16[2] = {(uint8_t)(n_frag >> 8), (uint8_t)n_frag};
        pchie_bytes_put(&b, n16, 2);
    }
    for (size_t i = 0; i < n_frag; ++i) pchie_bytes_put_u64be(&b, frags[i]);
    pchie_bytes_put_u64be(&b, 0);
    pchie_bytes_put_u64be(&b, 0);
    pchie_bytes_put_u8(&b, (uint8_t)termination);
    const size_t n = b.n < MAX_PAY ? b.n : MAX_PAY;
    memcpy(out, b.p, n);
    pchie_bytes_free(&b);
    return n;
}

static size_t craft_simple(uint8_t *out, uint8_t code, uint64_t a, uint64_t b_id, bool has_b, uint8_t flag) {
    pchie_bytebuf b;
    pchie_bytes_init(&b);
    pchie_bytes_put_u8(&b, code);
    pchie_bytes_put_u64be(&b, a);
    if (has_b) pchie_bytes_put_u64be(&b, b_id);
    else pchie_bytes_put_u8(&b, flag);
    const size_t n = b.n < MAX_PAY ? b.n : MAX_PAY;
    memcpy(out, b.p, n);
    pchie_bytes_free(&b);
    return n;
}

int main(void) {
    pchie_err err;
    const pchie_rest_config rest_cfg = {60000};
    const pchie_sleep_config sleep_cfg = {8 * 60 * 1000};
    pchie_rest_result rres;
    pchie_sleep_result sres;
    pchie_wake_result wres;
    pchie_dream_result dres;
    audit_result ar;
    uint8_t head[32];

    /* ============ POSITIVE A: mode 2 full cycle, audited journal-alone === */
    {
        scenario s;
        scen_init(&s);
        uint8_t dig[32];
        pchie_sha256((const uint8_t *)"synthetic-left-pack", 19, dig);
        check(pchie_dreamer_set_model(s.dreamer, PCHIE_DREAM_MODEL_LEFT, "synthetic-left", dig, &err) &&
                  pchie_dreamer_set_model(s.dreamer, PCHIE_DREAM_MODEL_META, "synthetic-meta", dig, &err),
              "A: two model identities registered for the dream records");
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 424242, &dres), "A: the mode 2 cycle completes and owes its ponder");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        const size_t n_recs = s.log.n;
        scen_free(&s); /* dreamer freed, chain destroyed: only the journal remains */
        audit_run(&frozen, head, &ar);
        check(ar.n_dreams == 1 && ar.n_citations == 1 && n_recs == 15,
              "A: the journal holds one dream and one citation");
        check(ar.p5 == 0, "A/P5: the journal replays to its head from the records alone");
        check(ar.p1 == 0, "A/P1: the dream is anchored to the exact journal state it cites");
        check(ar.p2 == 0, "A/P2: every cited fragment is a real record inside the sealed window");
        check(ar.p3 == 0, "A/P3: the sealed selection re-derives from the record alone (mode 2)");
        check(ar.p4 == 0, "A/P4: the citation resolves to the dream across its wake");
        /* the model identities ride inside the sealed record */
        dream_rec dr;
        size_t di = 0;
        for (size_t i = 0; i < frozen.n; ++i)
            if (frozen.len[i] >= 1 && frozen.payload[i][0] == PCHIE_DREAM_EV_DREAM) di = i;
        check(parse_dream(frozen.payload[di], frozen.len[di], &dr) && dr.n_models == 2 &&
                  strcmp(dr.model_name[0], "synthetic-left") == 0 &&
                  strcmp(dr.model_name[1], "synthetic-meta") == 0 &&
                  strcmp(dr.rng_name, PCHIE_DREAM_RNG_NAME) == 0 && dr.exc_version == PCHIE_DREAM_EXC_VERSION &&
                  dr.generated == 0,
              "A: the DREAM record carries both model identities, the RNG name and version, 0 tokens");
    }

    /* ============ POSITIVE B: mode 1 chronological ===================== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_CHRONOLOGICAL);
        cfg.fragment_count = 3;
        check(scen_cycle(&s, &cfg, 1, &dres), "B: the chronological cycle completes");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(audit_clean(&ar) && ar.n_dreams == 1, "B: the chronological dream's provenance audits clean");
    }

    /* ============ POSITIVE C: mode 3 excited =========================== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM_EXCITED);
        cfg.fragment_count = 5;
        check(scen_cycle(&s, &cfg, 999, &dres), "C: the excited cycle completes");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(audit_clean(&ar) && ar.n_dreams == 1,
              "C: the excited dream's selection re-derives as the perturbed order's prefix");
    }

    /* ============ POSITIVE D: windowed dream ========================== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_CHRONOLOGICAL);
        cfg.window = 4;
        cfg.fragment_count = 6;
        check(scen_cycle(&s, &cfg, 1, &dres) && dres.termination == PCHIE_DREAM_TERM_BUDGET,
              "D: the windowed dream terminates on budget");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(audit_clean(&ar), "D: the windowed dream audits clean, window floor enforced by P2/P3");
    }

    /* ============ POSITIVE E: two dreamt sleeps, one dreamless ======== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 8, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 7, &dres) && dres.dream_id == 1, "E: first dreamt sleep (dream 1)");
        /* a dreamless sleep between */
        check(pchie_dreamer_rest(s.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(s.dreamer, &sleep_cfg, &sres, &err) &&
                  pchie_dreamer_wake(s.dreamer, &wres, &err) && !wres.ponder_owed,
              "E: the dreamless sleep wakes with no citation");
        scen_experience(&s, 4, 0xCD);
        pchie_dream_config cfg3 = cfg_for(PCHIE_DREAM_MODE_RANDOM_EXCITED);
        check(scen_cycle(&s, &cfg3, 8, &dres) && dres.dream_id == 2, "E: second dreamt sleep (dream 2)");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(audit_clean(&ar) && ar.n_dreams == 2 && ar.n_citations == 2,
              "E: two dreams, two citations, sequential ids: provenance survives the whole cycle");
    }

    /* ============ POSITIVE F: ceiling-filtered dream (P3 tier) ======== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_CHRONOLOGICAL);
        cfg.max_fragment_len = 15; /* excludes the SLEEP act (17) and the longer records */
        cfg.fragment_count = 3;
        check(scen_cycle(&s, &cfg, 1, &dres), "F: the ceiling-filtered dream completes");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p1 == 0 && ar.p2 == 0 && ar.p4 == 0 && ar.p5 == 0 && ar.unparseable == 0,
              "F: the ceiling dream is anchored, referenced and cited correctly (P1/P2/P4/P5)");
        /* The seal does not carry max_fragment_len, so the journal-alone
         * audit's ceiling-free re-derivation cannot reproduce this
         * selection (F-1). With the ceiling the test itself applied, the
         * derivation verifies exactly. */
        check(ar.p3 > 0, "F: ceiling-free re-derivation cannot reproduce a ceiling dream (F-1, expected)");
        dream_rec dr;
        size_t di = 0;
        for (size_t i = 0; i < frozen.n; ++i)
            if (frozen.len[i] >= 1 && frozen.payload[i][0] == PCHIE_DREAM_EV_DREAM) di = i;
        bool ok = parse_dream(frozen.payload[di], frozen.len[di], &dr);
        if (ok) {
            uint64_t fidx[MAX_RECS];
            uint32_t flen[MAX_RECS];
            for (size_t j = 0; j < dr.snap_len; ++j) {
                fidx[j] = j;
                flen[j] = (uint32_t)frozen.len[j];
            }
            uint64_t sel[MAX_RECS];
            size_t n_sel = 0, n_elig = 0;
            rederive(fidx, flen, (size_t)dr.snap_len, dr.snap_len, dr.window, 15, dr.mode,
                     (double)dr.alpha_milli / 1000.0, dr.seed, dr.n_frag, sel, &n_sel, &n_elig);
            ok = n_sel == dr.n_frag;
            for (size_t f = 0; ok && f < dr.n_frag; ++f) ok = sel[f] == dr.frag[f];
        }
        check(ok, "F: with the applied ceiling known, the derivation verifies exactly");
    }

    /* ============ REFUSAL T1: chain broken, inside and outside the prefix =
     * The chain verifier refuses a tampered journal without localizing the
     * divergence (its documented behavior); the audit separates the cases:
     * damage inside the dream's cited prefix also breaks P1, damage after
     * the dream leaves the dream's own provenance intact and fails P5 only. */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 424242, &dres), "T1: setup cycle completes");
        scen_experience(&s, 3, 0xEE); /* records after the dream, outside its prefix */
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        frozen.payload[3][5] ^= 0xFF; /* one byte inside the cited prefix */
        audit_run(&frozen, head, &ar);
        check(ar.p5 > 0 && ar.p1 > 0,
              "T1a/P5+P1: a flipped byte in a source record refuses the journal and the anchor");
        frozen.payload[3][5] ^= 0xFF; /* restore */
        frozen.payload[frozen.n - 1][5] ^= 0xFF; /* one byte after the dream */
        audit_run(&frozen, head, &ar);
        check(ar.p5 > 0 && ar.p1 == 0 && ar.p3 == 0 && ar.p4 == 0,
              "T1b/P5: damage after the dream refuses the journal; the dream's provenance stands");
    }

    /* ============ REFUSAL T2: chain broken inside the DREAM record ==== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 424242, &dres), "T2: setup cycle completes");
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        size_t di = 0;
        for (size_t i = 0; i < frozen.n; ++i)
            if (frozen.len[i] >= 1 && frozen.payload[i][0] == PCHIE_DREAM_EV_DREAM) di = i;
        frozen.payload[di][40] ^= 0x01; /* inside the sealed snapshot head field */
        audit_run(&frozen, head, &ar);
        check(ar.p5 > 0, "T2/P5: a flipped byte inside the DREAM record's anchor refuses the journal");
    }

    /* ============ REFUSAL T3: transplanted (re-pointed) provenance ==== */
    {
        /* journal A: a genuine dream, captured */
        scenario a;
        scen_init(&a);
        scen_experience(&a, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&a, &cfg, 424242, &dres), "T3: the donor journal's cycle completes");
        uint8_t dream_pl[MAX_PAY], wake_pl[MAX_PAY], cite_pl[MAX_PAY];
        size_t dream_len = 0, wake_len = 0, cite_len = 0;
        for (size_t i = 0; i < a.log.n; ++i) {
            if (a.log.len[i] < 1) continue;
            if (a.log.payload[i][0] == PCHIE_DREAM_EV_DREAM) {
                memcpy(dream_pl, a.log.payload[i], a.log.len[i]);
                dream_len = a.log.len[i];
            }
            if (a.log.payload[i][0] == PCHIE_DREAM_EV_WAKE) {
                memcpy(wake_pl, a.log.payload[i], a.log.len[i]);
                wake_len = a.log.len[i];
            }
            if (a.log.payload[i][0] == PCHIE_DREAM_EV_PONDER_OWED) {
                memcpy(cite_pl, a.log.payload[i], a.log.len[i]);
                cite_len = a.log.len[i];
            }
        }
        scen_free(&a);
        /* journal B: same shape, different history (different filler), its
         * own genuine rest and sleep; then the donor's DREAM, WAKE and
         * citation payloads appended verbatim, properly chained into B. */
        scenario b;
        scen_init(&b);
        scen_experience(&b, 10, 0x77);
        check(pchie_dreamer_rest(b.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(b.dreamer, &sleep_cfg, &sres, &err),
              "T3: the recipient journal rests and sleeps on its own history");
        append_raw(&b.chain, dream_pl, dream_len);
        append_raw(&b.chain, wake_pl, wake_len);
        append_raw(&b.chain, cite_pl, cite_len);
        pchie_chain_head(&b.chain, head);
        journal_log frozen = b.log;
        scen_free(&b);
        audit_run(&frozen, head, &ar);
        check(ar.p5 == 0, "T3/P5: the recipient journal's own chain is intact");
        check(ar.p1 > 0, "T3/P1: the transplanted dream's anchor names another journal: refused");
    }

    /* ============ REFUSAL T4: forged selection, true anchor ========== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        check(pchie_dreamer_rest(s.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(s.dreamer, &sleep_cfg, &sres, &err),
              "T4: setup rests and sleeps");
        scen_snapshot(&s);
        const uint64_t L = s.snap.journal_length;
        uint8_t h[32];
        pchie_chain_head(&s.chain, h);
        /* mode 1's genuine selection of 3 is the chronological tail
         * L-3, L-2, L-1; the forger swaps the first two. */
        const uint64_t forged[3] = {L - 2, L - 3, L - 1};
        uint8_t pl[MAX_PAY];
        const size_t n = craft_dream(pl, 1, 1, PCHIE_DREAM_MODE_CHRONOLOGICAL, 1, 0, L, h, 350, forged, 3,
                                     PCHIE_DREAM_TERM_COMPLETED);
        append_raw(&s.chain, pl, n);
        /* and a WAKE + citation so only the derivation is wrong */
        const size_t wn = craft_simple(pl, PCHIE_DREAM_EV_WAKE, 1, 0, false, 1);
        append_raw(&s.chain, pl, wn);
        const size_t cn = craft_simple(pl, PCHIE_DREAM_EV_PONDER_OWED, 1, 1, true, 0);
        append_raw(&s.chain, pl, cn);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p5 == 0 && ar.p1 == 0 && ar.p2 == 0 && ar.p4 == 0,
              "T4: the forged record is well-formed, anchored and cited (only its derivation is false)");
        check(ar.p3 > 0, "T4/P3: a selection that does not re-derive from its record is refused");
    }

    /* ============ REFUSAL T4b: index cited from outside the window ==== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        check(pchie_dreamer_rest(s.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(s.dreamer, &sleep_cfg, &sres, &err),
              "T4b: setup rests and sleeps");
        scen_snapshot(&s);
        const uint64_t L = s.snap.journal_length;
        uint8_t h[32];
        pchie_chain_head(&s.chain, h);
        /* window 2 admits only L-2, L-1; the forger cites index 0 as well */
        const uint64_t forged[3] = {0, L - 2, L - 1};
        uint8_t pl[MAX_PAY];
        const size_t n = craft_dream(pl, 1, 1, PCHIE_DREAM_MODE_CHRONOLOGICAL, 1, 2, L, h, 350, forged, 3,
                                     PCHIE_DREAM_TERM_COMPLETED);
        append_raw(&s.chain, pl, n);
        const size_t wn = craft_simple(pl, PCHIE_DREAM_EV_WAKE, 1, 0, false, 1);
        append_raw(&s.chain, pl, wn);
        const size_t cn = craft_simple(pl, PCHIE_DREAM_EV_PONDER_OWED, 1, 1, true, 0);
        append_raw(&s.chain, pl, cn);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p2 > 0, "T4b/P2: a fragment cited from outside the sealed window is refused");
    }

    /* ============ REFUSAL T5: missing provenance ====================== */
    {
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        check(pchie_dreamer_rest(s.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(s.dreamer, &sleep_cfg, &sres, &err),
              "T5: setup rests and sleeps");
        scen_snapshot(&s);
        const uint64_t L = s.snap.journal_length;
        uint8_t zero_head[32];
        memset(zero_head, 0, sizeof zero_head);
        const uint64_t tail3[3] = {L - 3, L - 2, L - 1};
        uint8_t pl[MAX_PAY];
        /* (a) the anchor zeroed out */
        size_t n = craft_dream(pl, 1, 1, PCHIE_DREAM_MODE_CHRONOLOGICAL, 1, 0, L, zero_head, 350, tail3, 3,
                               PCHIE_DREAM_TERM_COMPLETED);
        append_raw(&s.chain, pl, n);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        audit_run(&frozen, head, &ar);
        check(ar.p1 > 0, "T5a/P1: a dream record with no anchor head is refused");
        /* (b) a truncated DREAM payload, in a fresh journal of the same shape */
        scenario t;
        scen_init(&t);
        scen_experience(&t, 10, 0xAB);
        check(pchie_dreamer_rest(t.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(t.dreamer, &sleep_cfg, &sres, &err),
              "T5b: setup rests and sleeps");
        scen_snapshot(&t);
        uint8_t th[32];
        pchie_chain_head(&t.chain, th);
        const uint64_t L2 = t.snap.journal_length;
        const uint64_t tail3b[3] = {L2 - 3, L2 - 2, L2 - 1};
        n = craft_dream(pl, 1, 1, PCHIE_DREAM_MODE_CHRONOLOGICAL, 1, 0, L2, th, 350, tail3b, 3,
                        PCHIE_DREAM_TERM_COMPLETED);
        append_raw(&t.chain, pl, 20); /* cut mid-layout */
        pchie_chain_head(&t.chain, head);
        journal_log frozen2 = t.log;
        scen_free(&t);
        audit_run(&frozen2, head, &ar);
        check(ar.unparseable > 0, "T5b: a truncated dream record carries no auditable provenance: refused");
        /* (c) a DREAM record citing zero fragments */
        scenario u;
        scen_init(&u);
        scen_experience(&u, 10, 0xAB);
        check(pchie_dreamer_rest(u.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(u.dreamer, &sleep_cfg, &sres, &err),
              "T5c: setup rests and sleeps");
        scen_snapshot(&u);
        uint8_t uh[32];
        pchie_chain_head(&u.chain, uh);
        const uint64_t L3 = u.snap.journal_length;
        n = craft_dream(pl, 1, 1, PCHIE_DREAM_MODE_CHRONOLOGICAL, 1, 0, L3, uh, 350, tail3, 0,
                        PCHIE_DREAM_TERM_COMPLETED);
        append_raw(&u.chain, pl, n);
        pchie_chain_head(&u.chain, head);
        journal_log frozen3 = u.log;
        scen_free(&u);
        audit_run(&frozen3, head, &ar);
        check(ar.p2 > 0, "T5c/P2: a dream record citing no fragments is refused");
        scen_free(&s);
    }

    /* ============ REFUSAL T6: forged citations ======================== */
    {
        /* (a) a citation for a dream that does not exist */
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 424242, &dres), "T6a: setup cycle completes");
        uint8_t pl[MAX_PAY];
        const size_t cn = craft_simple(pl, PCHIE_DREAM_EV_PONDER_OWED, 99, 1, true, 0);
        append_raw(&s.chain, pl, cn);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p4 > 0, "T6a/P4: a citation for a nonexistent dream is refused");
    }
    {
        /* (b) a citation naming a real dream under the wrong sleep */
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        pchie_dream_config cfg = cfg_for(PCHIE_DREAM_MODE_RANDOM);
        check(scen_cycle(&s, &cfg, 424242, &dres), "T6b: setup cycle completes");
        uint8_t pl[MAX_PAY];
        const size_t cn = craft_simple(pl, PCHIE_DREAM_EV_PONDER_OWED, 1, 99, true, 0);
        append_raw(&s.chain, pl, cn);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p4 > 0, "T6b/P4: a citation re-pointed at the wrong sleep is refused");
    }
    {
        /* (c) a WAKE claiming a dream its sleep never held */
        scenario s;
        scen_init(&s);
        scen_experience(&s, 10, 0xAB);
        check(pchie_dreamer_rest(s.dreamer, &rest_cfg, &rres, &err) &&
                  pchie_dreamer_sleep(s.dreamer, &sleep_cfg, &sres, &err),
              "T6c: setup rests and sleeps, and does not dream");
        uint8_t pl[MAX_PAY];
        const size_t wn = craft_simple(pl, PCHIE_DREAM_EV_WAKE, 1, 0, false, 1);
        append_raw(&s.chain, pl, wn);
        const size_t cn = craft_simple(pl, PCHIE_DREAM_EV_PONDER_OWED, 1, 1, true, 0);
        append_raw(&s.chain, pl, cn);
        pchie_chain_head(&s.chain, head);
        journal_log frozen = s.log;
        scen_free(&s);
        audit_run(&frozen, head, &ar);
        check(ar.p4 > 0, "T6c/P4: a wake claiming a dream that never happened is refused");
    }

    printf("[DPROV] %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail);
    return g_fail == 0 ? 0 : 1;
}
