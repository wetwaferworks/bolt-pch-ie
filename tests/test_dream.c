/* Rest & dream functions tests (Gizmo Addendum v0.3, Dec 8, 2026, plus JD's
 * wake-ponder amendment; built Dec 8, 2026): the state machine admits only
 * AWAKE -> RESTING -> SLEEPING -> (DREAMING) -> AWAKE and fails closed on
 * every illegal transition; fragment selection is reproducible from its seed
 * (twin journals with identical histories dream identical dreams, byte for
 * byte in the seal); a dream never modifies the experiential journal (the
 * prefix is byte-identical and the chain verifies); one dream per sleep;
 * waking from a dreamt sleep seals the PONDER OWED citation naming the
 * dream, waking from a dreamless sleep seals none; DREAM-00 makes no dream;
 * a dream cannot act. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _GNU_SOURCE
#include "pchie_c/dream.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[DREAM] %-74s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ---- journal observer: records every appended record's payload ---- */
typedef struct {
    size_t n;
    uint8_t code[96];
    size_t len[96];
    uint8_t payload[96][256];
} journal_log;
static void observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    journal_log *log = ctx;
    if (!r || log->n >= 96) return;
    const size_t n = r->payload_len < 256 ? r->payload_len : 256;
    memcpy(log->payload[log->n], r->payload, n);
    log->len[log->n] = r->payload_len;
    log->code[log->n] = r->payload_len ? r->payload[0] : 0;
    ++log->n;
}
static size_t count_code(const journal_log *log, size_t from, uint8_t code) {
    size_t n = 0;
    for (size_t i = from; i < log->n; ++i)
        if (log->code[i] == code) ++n;
    return n;
}

/* ---- fault-injecting observer for the wake-transaction checks ----
 * Logs like observe(), and, while armed, marks the chain detached the moment
 * a WAKE record lands: the ratchet chain then refuses the next append (the
 * citation) until a re-root, which is the chain's own documented failure
 * mode for a restored head. */
typedef struct {
    journal_log log;
    pchie_hash_chain *chain;
    bool detach_on_wake;
} fault_journal;
static void observe_fault(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    fault_journal *fj = ctx;
    if (!r) return;
    observe(&fj->log, c, r);
    if (fj->detach_on_wake && r->payload_len >= 1 && r->payload[0] == PCHIE_DREAM_EV_WAKE)
        fj->chain->detached = true;
}

/* Append one "experience" record directly (the test plays the harness): a
 * CUSTOM record whose payload is a code byte plus filler, of a chosen size. */
static void append_experience(pchie_hash_chain *chain, uint8_t code, size_t payload_len) {
    uint8_t buf[256];
    memset(buf, 0xAB, sizeof buf);
    buf[0] = code;
    const pchie_chain_record r = {PCHIE_REC_CUSTOM, buf, payload_len};
    const char *err = NULL;
    if (!pchie_chain_append(chain, &r, &err)) {
        printf("[DREAM] setup append failed: %s\n", err ? err : "?");
        ++g_fail;
    }
}

/* Build the snapshot describing the chain as the observer saw it. */
static void build_snapshot(const pchie_hash_chain *chain, const journal_log *log, pchie_episodic_fragment *frags,
                           pchie_episodic_snapshot *snap) {
    for (size_t i = 0; i < log->n; ++i) {
        frags[i].journal_index = i;
        frags[i].payload_len = (uint32_t)log->len[i];
    }
    snap->fragments = frags;
    snap->count = log->n;
    snap->journal_length = pchie_chain_length(chain);
    pchie_chain_head(chain, snap->journal_head);
}

/* Walk a DREAM record payload with a cursor; extract the fragment indices. */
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
static bool parse_dream_fragments(const uint8_t *pl, size_t len, uint64_t *ids_out, size_t *n_out, int *mode_out,
                                  uint32_t *alpha_milli_out) {
    size_t pos = 0;
    if (len < 1 || pl[0] != PCHIE_DREAM_EV_DREAM) return false;
    pos = 1 + 8 + 8; /* code, dream id, sleep id */
    if (pos >= len) return false;
    *mode_out = pl[pos++];
    if (len - pos < 4) return false;
    const uint32_t rng_len = rd_u32be(pl + pos);
    pos += 4 + rng_len; /* lp rng name */
    pos += 8 + 8 + 8;   /* seed, window, snapshot length */
    pos += 32;          /* snapshot head */
    if (len - pos < 4) return false;
    *alpha_milli_out = rd_u32be(pl + pos);
    pos += 4;
    pos += 1; /* excitation version */
    if (pos >= len) return false;
    const unsigned n_models = pl[pos++];
    for (unsigned m = 0; m < n_models; ++m) {
        if (len - pos < 4) return false;
        const uint32_t nl = rd_u32be(pl + pos);
        pos += 4 + nl + 32;
    }
    if (len - pos < 2) return false;
    const unsigned nf = ((unsigned)pl[pos] << 8) | pl[pos + 1];
    pos += 2;
    if (len - pos < nf * 8) return false;
    for (unsigned i = 0; i < nf; ++i) {
        ids_out[i] = rd_u64be(pl + pos);
        pos += 8;
    }
    *n_out = nf;
    return true;
}

static pchie_dream_config dream_cfg(int mode) {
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

int main(void) {
    pchie_err err;
    const pchie_rest_config rest_cfg = {60000};
    const pchie_sleep_config sleep_cfg = {8 * 60 * 1000};

    /* ---- the twin journals: identical histories must dream identical dreams ---- */
    pchie_hash_chain chainA, chainB;
    pchie_chain_init_sha256(&chainA);
    pchie_chain_init_sha256(&chainB);
    journal_log logA, logB;
    memset(&logA, 0, sizeof logA);
    memset(&logB, 0, sizeof logB);
    chainA.observer = observe;
    chainA.observer_ctx = &logA;
    chainB.observer = observe;
    chainB.observer_ctx = &logB;
    pchie_dreamer *dA = pchie_dreamer_new();
    pchie_dreamer *dB = pchie_dreamer_new();
    pchie_dreamer_bind_journal(dA, &chainA);
    pchie_dreamer_bind_journal(dB, &chainB);
    uint8_t model_digest[32];
    pchie_sha256((const uint8_t *)"synthetic-left-pack", 19, model_digest);
    check(pchie_dreamer_set_model(dA, PCHIE_DREAM_MODEL_LEFT, "synthetic-left", model_digest, &err) &&
              pchie_dreamer_set_model(dB, PCHIE_DREAM_MODEL_LEFT, "synthetic-left", model_digest, &err),
          "model identities registered on both dreamers");
    check(!pchie_dreamer_set_model(dA, 7, "nope", model_digest, &err), "a bad model slot is refused");

    /* Illegal transitions from AWAKE fail closed and seal nothing. */
    pchie_dream_result dres;
    pchie_episodic_snapshot snap;
    pchie_episodic_fragment frags[96];
    pchie_dream_config cfg2 = dream_cfg(PCHIE_DREAM_MODE_RANDOM);
    check(!pchie_dreamer_dream(dA, &snap, &cfg2, 1, &dres, &err) && err.msg[0],
          "dream while awake fails closed (plain error)");
    pchie_sleep_result sres;
    check(!pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err), "sleep while awake fails closed (rest comes first)");
    pchie_wake_result wres;
    check(!pchie_dreamer_wake(dA, &wres, &err), "wake while awake fails closed");
    check(pchie_chain_length(&chainA) == 0 && pchie_dreamer_state(dA) == PCHIE_DREAM_STATE_AWAKE,
          "the refused transitions sealed nothing and moved nothing");

    /* Identical experience histories on both chains (varied payload sizes). */
    const size_t exp_lens[10] = {6, 12, 40, 9, 22, 17, 33, 8, 27, 14};
    for (int i = 0; i < 10; ++i) {
        append_experience(&chainA, (uint8_t)(40 + i), exp_lens[i]);
        append_experience(&chainB, (uint8_t)(40 + i), exp_lens[i]);
    }
    uint8_t headA[32], headB[32];
    pchie_chain_head(&chainA, headA);
    pchie_chain_head(&chainB, headB);
    check(memcmp(headA, headB, 32) == 0 && logA.n == 10, "twin journals hold identical histories");

    /* Rest, then sleep, on both. Illegal moves inside the states refuse. */
    pchie_rest_result rres;
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_rest(dB, &rest_cfg, &rres, &err) &&
              pchie_dreamer_state(dA) == PCHIE_DREAM_STATE_RESTING && count_code(&logA, 0, PCHIE_DREAM_EV_REST) == 1,
          "rest seals one REST act (27) and enters RESTING");
    check(!pchie_dreamer_rest(dA, &rest_cfg, &rres, &err), "rest while resting fails closed");
    const pchie_sleep_config unbounded = {0};
    check(!pchie_dreamer_sleep(dA, &unbounded, &sres, &err), "sleep without a duration bound fails closed");
    check(pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err) && sres.sleep_id == 1 &&
              pchie_dreamer_sleep(dB, &sleep_cfg, &sres, &err) &&
              pchie_dreamer_state(dA) == PCHIE_DREAM_STATE_SLEEPING &&
              count_code(&logA, 0, PCHIE_DREAM_EV_SLEEP) == 1,
          "sleep seals one SLEEP act (28) with sleep id 1 and enters SLEEPING");
    check(!pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err) && !pchie_dreamer_rest(dA, &rest_cfg, &rres, &err),
          "sleep while sleeping and rest while sleeping both fail closed");

    /* The journal as the dream will see it: prefix pinned for the immutability
     * checks (everything up to the dream is experience + acts). */
    const size_t prefix_n = logA.n;
    uint8_t prefix[96][256];
    size_t prefix_len[96];
    memcpy(prefix, logA.payload, sizeof prefix);
    memcpy(prefix_len, logA.len, sizeof prefix_len);
    uint8_t prefix_head[32];
    pchie_chain_head(&chainA, prefix_head);
    const size_t prefix_chain_len = pchie_chain_length(&chainA);

    /* A snapshot that does not describe the bound journal is refused. */
    build_snapshot(&chainA, &logA, frags, &snap);
    pchie_episodic_snapshot bad = snap;
    bad.journal_head[0] ^= 0xFF;
    check(!pchie_dreamer_dream(dA, &bad, &cfg2, 42, &dres, &err), "a snapshot with a foreign head is refused");
    bad = snap;
    bad.journal_length += 1;
    check(!pchie_dreamer_dream(dA, &bad, &cfg2, 42, &dres, &err), "a snapshot with a foreign length is refused");
    pchie_dream_config cfg0 = dream_cfg(PCHIE_DREAM_MODE_REST_ONLY);
    check(!pchie_dreamer_dream(dA, &snap, &cfg0, 42, &dres, &err) &&
              count_code(&logA, 0, PCHIE_DREAM_EV_DREAM) == 0,
          "DREAM-00 makes no dream and seals no DREAM record");

    /* The mode 2 dream, on both twins, same seed: identical selections, and
     * the sealed records byte-identical. */
    pchie_dream_result dresA, dresB;
    build_snapshot(&chainA, &logA, frags, &snap);
    check(pchie_dreamer_dream(dA, &snap, &cfg2, 424242, &dresA, &err), "the first dream seals (mode 2)");
    build_snapshot(&chainB, &logB, frags, &snap);
    check(pchie_dreamer_dream(dB, &snap, &cfg2, 424242, &dresB, &err), "the twin dream seals (mode 2)");
    bool same_sel = dresA.n_fragments == dresB.n_fragments && dresA.n_fragments == 4;
    for (size_t i = 0; same_sel && i < dresA.n_fragments; ++i)
        same_sel = dresA.fragment_index[i] == dresB.fragment_index[i];
    check(same_sel, "same seed + same journal state = the same selection (reproducible)");
    check(logA.len[logA.n - 1] == logB.len[logB.n - 1] &&
              memcmp(logA.payload[logA.n - 1], logB.payload[logB.n - 1], logA.len[logA.n - 1]) == 0,
          "the twin DREAM seals are byte-identical");
    {
        uint64_t ids[64];
        size_t n_ids = 0;
        int mode_seen = -1;
        uint32_t alpha_seen = 0;
        check(parse_dream_fragments(logA.payload[logA.n - 1], logA.len[logA.n - 1], ids, &n_ids, &mode_seen,
                                    &alpha_seen) &&
                  n_ids == dresA.n_fragments && mode_seen == PCHIE_DREAM_MODE_RANDOM && alpha_seen == 350,
              "the DREAM record parses: mode and alpha as configured, fragments as selected");
        bool ids_match = n_ids == dresA.n_fragments;
        for (size_t i = 0; ids_match && i < n_ids; ++i) ids_match = ids[i] == dresA.fragment_index[i];
        check(ids_match, "the sealed fragment identifiers match the returned selection, in order");
    }
    check(dresA.generated_tokens == 0 && dresA.termination == PCHIE_DREAM_TERM_COMPLETED &&
              dresA.dream_id == 1 && dresA.sleep_id == 1,
          "the dream result is honest at this layer: 0 generated tokens, ids in order");

    /* Journal immutability: the dream added exactly one record; the prefix is
     * byte-identical; the whole chain replays and verifies. */
    check(pchie_chain_length(&chainA) == prefix_chain_len + 1 && logA.n == prefix_n + 1,
          "the dream added exactly one journal record");
    bool prefix_same = true;
    for (size_t i = 0; i < prefix_n; ++i)
        prefix_same = prefix_same && logA.len[i] == prefix_len[i] &&
                      memcmp(logA.payload[i], prefix[i], prefix_len[i]) == 0;
    check(prefix_same, "every pre-dream journal record is byte-identical after the dream");
    {
        pchie_chain_record recs[96];
        for (size_t i = 0; i < logA.n; ++i) {
            recs[i].kind = PCHIE_REC_CUSTOM;
            recs[i].payload = logA.payload[i];
            recs[i].payload_len = logA.len[i];
        }
        pchie_hash_chain scratch;
        pchie_chain_init_sha256(&scratch);
        uint8_t head[32];
        pchie_chain_head(&chainA, head);
        const pchie_chain_verify_result vr =
            pchie_chain_verify(&scratch, recs, logA.n, head, 32);
        check(vr.ok, "the journal hash chain verifies end to end after the dream");
        pchie_chain_destroy(&scratch);
    }

    /* One dream per sleep; a dream cannot act. */
    const size_t len_before = pchie_chain_length(&chainA);
    build_snapshot(&chainA, &logA, frags, &snap);
    check(!pchie_dreamer_dream(dA, &snap, &cfg2, 777, &dres, &err) &&
              pchie_chain_length(&chainA) == len_before,
          "a second dream in the same sleep fails closed and seals nothing");
    check(!pchie_dream_attempt_action(&dresA, "open the door", &err) && err.msg[0],
          "attempting to act on a dream fails closed (the named non-path)");

    /* Wake after the dreamt sleep: WAKE (30), then the citation (31). */
    const size_t logn_wake = logA.n;
    check(pchie_dreamer_wake(dA, &wres, &err) && wres.dreamt && wres.ponder_owed && wres.dream_id == 1 &&
              wres.sleep_id == 1 && pchie_dreamer_state(dA) == PCHIE_DREAM_STATE_AWAKE,
          "waking from a dreamt sleep reports the wake-ponder debt");
    check(logA.n == logn_wake + 2 && logA.code[logn_wake] == PCHIE_DREAM_EV_WAKE &&
              logA.code[logn_wake + 1] == PCHIE_DREAM_EV_PONDER_OWED &&
              rd_u64be(logA.payload[logn_wake + 1] + 1) == 1,
          "the wake seals WAKE (30) then PONDER OWED (31) citing dream 1, in that order");
    check(pchie_dreamer_wake(dB, &wres, &err), "the twin wakes too");

    /* A dreamless sleep seals no citation. */
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err) &&
              sres.sleep_id == 2,
          "a second sleep begins (id 2)");
    const size_t logn_w2 = logA.n;
    check(pchie_dreamer_wake(dA, &wres, &err) && !wres.dreamt && !wres.ponder_owed && wres.sleep_id == 2 &&
              logA.n == logn_w2 + 1 && logA.code[logn_w2] == PCHIE_DREAM_EV_WAKE &&
              count_code(&logA, 0, PCHIE_DREAM_EV_PONDER_OWED) == 1,
          "waking from a dreamless sleep seals WAKE only: no citation");

    /* Wake from rest: no sleep id, no citation. */
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_wake(dA, &wres, &err) &&
              wres.sleep_id == 0 && !wres.ponder_owed,
          "waking from rest seals WAKE with sleep id 0");

    /* Mode 1 (chronological) and the window / length filters, exactly known. */
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err),
          "a third sleep begins for the mode pins");
    build_snapshot(&chainA, &logA, frags, &snap);
    const size_t total = snap.journal_length;
    pchie_dream_config cfg1 = dream_cfg(PCHIE_DREAM_MODE_CHRONOLOGICAL);
    cfg1.fragment_count = 3;
    check(pchie_dreamer_dream(dA, &snap, &cfg1, 1, &dres, &err) && dres.n_fragments == 3 &&
              dres.fragment_index[0] == total - 3 && dres.fragment_index[1] == total - 2 &&
              dres.fragment_index[2] == total - 1,
          "DREAM-01 replays the most recent fragments chronologically");
    check(pchie_dreamer_wake(dA, &wres, &err), "wake after the chronological dream");
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err),
          "a fourth sleep begins for the filter pins");
    build_snapshot(&chainA, &logA, frags, &snap);
    pchie_dream_config cfgw = dream_cfg(PCHIE_DREAM_MODE_CHRONOLOGICAL);
    cfgw.window = 2;
    cfgw.fragment_count = 6;
    const size_t total2 = snap.journal_length;
    check(pchie_dreamer_dream(dA, &snap, &cfgw, 1, &dres, &err) && dres.eligible == 2 && dres.n_fragments == 2 &&
              dres.fragment_index[0] == total2 - 2 && dres.fragment_index[1] == total2 - 1 &&
              dres.termination == PCHIE_DREAM_TERM_BUDGET,
          "the window bounds eligibility; an unfilled count terminates as BUDGET");
    check(pchie_dreamer_wake(dA, &wres, &err), "wake after the windowed dream");
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err),
          "a fifth sleep begins for the length-filter pin");
    build_snapshot(&chainA, &logA, frags, &snap);
    pchie_dream_config cfgl = dream_cfg(PCHIE_DREAM_MODE_CHRONOLOGICAL);
    cfgl.max_fragment_len = 5; /* every record in this journal is longer than 5 bytes */
    const size_t len5 = pchie_chain_length(&chainA);
    check(!pchie_dreamer_dream(dA, &snap, &cfgl, 1, &dres, &err) && pchie_chain_length(&chainA) == len5,
          "a length ceiling that excludes everything refuses the dream, sealing nothing");
    cfgl.max_fragment_len = 9; /* only the REST acts (9 bytes) are eligible now */
    size_t rest_eligible = 0;
    for (size_t i = 0; i < snap.count; ++i)
        if (snap.fragments[i].payload_len <= 9) ++rest_eligible;
    check(pchie_dreamer_dream(dA, &snap, &cfgl, 1, &dres, &err) && dres.eligible == rest_eligible &&
              dres.eligible > 0,
          "the length ceiling admits exactly the fragments under it");
    check(pchie_dreamer_wake(dA, &wres, &err), "wake after the filtered dream");

    /* Mode 3 on a fresh dreamer over the same journal shape: runs, records
     * alpha, and stays inside the eligible pool. */
    check(pchie_dreamer_rest(dA, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dA, &sleep_cfg, &sres, &err),
          "a sixth sleep begins for the mode 3 pin");
    build_snapshot(&chainA, &logA, frags, &snap);
    pchie_dream_config cfg3 = dream_cfg(PCHIE_DREAM_MODE_RANDOM_EXCITED);
    cfg3.fragment_count = 5;
    check(pchie_dreamer_dream(dA, &snap, &cfg3, 999, &dres, &err) && dres.mode == PCHIE_DREAM_MODE_RANDOM_EXCITED &&
              dres.alpha > 0.349 && dres.alpha < 0.351 && dres.n_fragments >= 1 &&
              dres.n_fragments <= PCHIE_DREAM_MAX_FRAGMENTS,
          "DREAM-03 dreams with the recorded excitation coefficient");
    {
        bool in_pool = true;
        for (size_t i = 0; i < dres.n_fragments; ++i)
            in_pool = in_pool && dres.fragment_index[i] < snap.journal_length;
        check(in_pool, "every mode 3 fragment comes from the eligible journal");
    }
    check(pchie_dreamer_wake(dA, &wres, &err) && wres.ponder_owed, "the mode 3 wake owes its ponder too");

    /* ---- the wake transaction: a failed citation seal must never duplicate WAKE ----
     * Fault injection through the chain's own documented failure mode. The
     * journal here is a ratchet chain; a fault observer, fired the moment the
     * WAKE seal lands, marks the chain detached (the state a restored ratchet
     * head is in), in which pchie_chain_append refuses until a re-root. The
     * PONDER OWED citation seal therefore fails after the WAKE seal has
     * succeeded: the partial commit at the heart of the wake transaction. */
    {
        pchie_hash_chain chainR;
        pchie_ratchet_genesis gen;
        pchie_ratchet_genesis_init(&gen);
        pchie_sha256((const uint8_t *)"wake-recovery-weights", 21, gen.weights_sha256);
        gen.weights_len = 32;
        gen.run_id = "dream-wake-recovery";
        gen.harness_version = "test_dream";
        const char *cerr = NULL;
        check(pchie_chain_init_ratchet(&chainR, &gen, &cerr), "the recovery journal (a ratchet chain) initializes");
        fault_journal fj;
        memset(&fj, 0, sizeof fj);
        fj.chain = &chainR;
        chainR.observer = observe_fault;
        chainR.observer_ctx = &fj;
        pchie_dreamer *dR = pchie_dreamer_new();
        pchie_dreamer_bind_journal(dR, &chainR);
        for (int i = 0; i < 6; ++i) append_experience(&chainR, (uint8_t)(50 + i), 10 + (size_t)i * 3);
        check(pchie_dreamer_rest(dR, &rest_cfg, &rres, &err) && pchie_dreamer_sleep(dR, &sleep_cfg, &sres, &err) &&
                  sres.sleep_id == 1,
              "the recovery dreamer rests and sleeps (sleep 1)");
        pchie_episodic_fragment rfrags[96];
        pchie_episodic_snapshot rsnap;
        build_snapshot(&chainR, &fj.log, rfrags, &rsnap);
        check(pchie_dreamer_dream(dR, &rsnap, &cfg2, 31337, &dres, &err) && dres.dream_id == 1,
              "the recovery dreamer dreams (dream 1)");

        fj.detach_on_wake = true;
        const size_t lognR = fj.log.n;
        check(!pchie_dreamer_wake(dR, &wres, &err), "a wake whose citation seal fails reports failure");
        check(count_code(&fj.log, 0, PCHIE_DREAM_EV_WAKE) == 1 &&
                  count_code(&fj.log, 0, PCHIE_DREAM_EV_PONDER_OWED) == 0 &&
                  pchie_dreamer_state(dR) == PCHIE_DREAM_STATE_SLEEPING,
              "the failed wake sealed WAKE once, no citation, and the dreamer still sleeps");
        check(fj.log.n == lognR + 1 && fj.log.code[lognR] == PCHIE_DREAM_EV_WAKE &&
                  rd_u64be(fj.log.payload[lognR] + 1) == 1 && fj.log.payload[lognR][9] == 1,
              "the journal alone shows the debt: a dreamt WAKE for sleep 1 with no citation after it");
        check(!pchie_dreamer_wake(dR, &wres, &err) && fj.log.n == lognR + 1 &&
                  count_code(&fj.log, 0, PCHIE_DREAM_EV_WAKE) == 1,
              "a retry while the journal still refuses seals nothing new");

        uint8_t det[32];
        pchie_sha256((const uint8_t *)"wake-recovery-resume", 20, det);
        check(pchie_chain_reroot(&chainR, "resume", "dream-wake-recovery", det, 32, &cerr),
              "the journal is re-rooted (the chain's own remedy for a detached head)");
        fj.detach_on_wake = false;
        check(pchie_dreamer_wake(dR, &wres, &err) && wres.ponder_owed && wres.dream_id == 1 && wres.sleep_id == 1 &&
                  pchie_dreamer_state(dR) == PCHIE_DREAM_STATE_AWAKE,
              "the retry completes the wake and reports the debt it discharged");
        check(count_code(&fj.log, 0, PCHIE_DREAM_EV_WAKE) == 1,
              "exactly one WAKE seal for the waking, however many retries it took");
        check(count_code(&fj.log, 0, PCHIE_DREAM_EV_PONDER_OWED) == 1 &&
                  fj.log.code[fj.log.n - 1] == PCHIE_DREAM_EV_PONDER_OWED &&
                  rd_u64be(fj.log.payload[fj.log.n - 1] + 1) == 1,
              "the retry sealed exactly the outstanding citation, citing dream 1, last in the journal");
        const size_t logn_end = fj.log.n;
        check(!pchie_dreamer_wake(dR, &wres, &err) && fj.log.n == logn_end,
              "a further wake after completion fails closed and seals nothing");
        pchie_dreamer_free(dR);
        pchie_chain_destroy(&chainR);
    }

    pchie_dreamer_free(dA);
    pchie_dreamer_free(dB);
    pchie_chain_destroy(&chainA);
    pchie_chain_destroy(&chainB);
    printf("[DREAM] %s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail);
    return g_fail == 0 ? 0 : 1;
}
