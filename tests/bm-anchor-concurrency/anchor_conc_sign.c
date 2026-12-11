/* Crew BM investigation harness: concurrent signing stress with instrumentation.
 * Replicates the verifier's sign_worker protocol (retry on failure, break on
 * "exhausted", 20 ms sleep) but records per-message tries, final error string,
 * and per-call durations, and checks the safety invariants at the end
 * (distinct leaves, all verify, next_q == successes).
 * Usage: anchor_conc_sign <dir> <threads> <per> <max_tries> <sleep_us>
 * Exit 0 if all messages signed and invariants hold; 1 otherwise. */
#define _GNU_SOURCE
#include "pchie_c/anchor.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

typedef struct {
    const char *kp;
    int t, per, max_tries, sleep_us;
    uint8_t (*sigs)[PCHIE_HBS_SIG_LEN];
    size_t *slen;
    char **msgs;
    int *slot;      /* per-thread slot counter (own storage, starts at t*per) */
    int *tries;     /* per-message tries used */
    double *dur;    /* per-message wall duration of the successful call */
    char (*lasterr)[160]; /* per-message final error string ("" if ok) */
    atomic_int *errors;
} job;

static void *worker(void *arg) {
    job *j = arg;
    for (int i = 0; i < j->per; ++i) {
        char *m;
        if (asprintf(&m, "concurrent %d/%d", j->t, i) < 0) exit(2);
        bool ok = false;
        const char *err = "";
        int used = 0;
        double t0 = 0, t1 = 0;
        for (int tries = 0; tries < j->max_tries; ++tries) {
            used = tries + 1;
            size_t sl = 0;
            uint8_t sig[PCHIE_HBS_SIG_LEN];
            t0 = now_s();
            if (pchie_anchor_sign_persist(j->kp, m, sig, &sl, &err)) {
                t1 = now_s();
                const int k = (*j->slot)++;
                memcpy(j->sigs[k], sig, sl);
                j->slen[k] = sl;
                j->msgs[k] = m;
                j->dur[k] = t1 - t0;
                ok = true;
                break;
            }
            if (err && strstr(err, "exhausted")) break;
            usleep(j->sleep_us);
        }
        const int k = j->t * j->per + i;
        j->tries[k] = used;
        if (!ok) {
            atomic_fetch_add(j->errors, 1);
            snprintf(j->lasterr[k], 160, "%s", err ? err : "(null)");
            free(m);
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "usage: %s <dir> <threads> <per> <max_tries> <sleep_us>\n", argv[0]); return 2; }
    const char *dir = argv[1];
    const int threads = atoi(argv[2]), per = atoi(argv[3]);
    const int max_tries = atoi(argv[4]), sleep_us = atoi(argv[5]);
    const int total = threads * per;
    const char *err = "";
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    if (system(cmd) != 0) return 2;
    if (!pchie_anchor_mkdir_p(dir)) { fprintf(stderr, "mkdir fail\n"); return 2; }
    if (!pchie_anchor_keygen(dir, "pchie.anchor.bm.concurrent", &err)) { fprintf(stderr, "keygen: %s\n", err); return 2; }
    char *kp, *pubp;
    if (asprintf(&kp, "%s/signing.key", dir) < 0 || asprintf(&pubp, "%s/public.key", dir) < 0) return 2;
    char *pubhex = pchie_anchor_trim_dup(NULL);
    {
        char *raw = NULL; size_t n = 0;
        if (!pchie_anchor_slurp(pubp, &raw, &n, &err)) { fprintf(stderr, "slurp pub: %s\n", err); return 2; }
        free(pubhex); pubhex = pchie_anchor_trim_dup(raw); free(raw);
    }
    uint8_t pub[48]; size_t pn = 0;
    if (!pchie_anchor_unhex(pubhex, pub, 48, &pn, &err)) { fprintf(stderr, "unhex pub: %s\n", err); return 2; }

    uint8_t (*sigs)[PCHIE_HBS_SIG_LEN] = calloc(total, sizeof *sigs);
    size_t *slen = calloc(total, sizeof *slen);
    char **msgs = calloc(total, sizeof *msgs);
    int *slots = calloc(threads, sizeof *slots);
    int *tries = calloc(total, sizeof *tries);
    double *dur = calloc(total, sizeof *dur);
    char (*lasterr)[160] = calloc(total, sizeof *lasterr);
    atomic_int errors = 0;
    pthread_t *pool = calloc(threads, sizeof *pool);
    job *jobs = calloc(threads, sizeof *jobs);
    const double start = now_s();
    for (int t = 0; t < threads; ++t) {
        slots[t] = t * per;
        jobs[t] = (job){kp, t, per, max_tries, sleep_us, sigs, slen, msgs, &slots[t], tries, dur, lasterr, &errors};
        pthread_create(&pool[t], NULL, worker, &jobs[t]);
    }
    for (int t = 0; t < threads; ++t) pthread_join(pool[t], NULL);
    const double wall = now_s() - start;

    size_t n = 0, nuniq = 0;
    bool all_verify = true;
    uint32_t *qs = calloc(total, sizeof *qs);
    size_t nq = 0;
    for (int k = 0; k < total; ++k) {
        if (!msgs[k] || slen[k] == 0) continue;
        const uint8_t *sg = sigs[k];
        qs[nq++] = ((uint32_t)sg[0] << 24) | ((uint32_t)sg[1] << 16) | ((uint32_t)sg[2] << 8) | (uint32_t)sg[3];
        ++n;
        all_verify &= pchie_hbs_verify(pub, (const uint8_t *)msgs[k], strlen(msgs[k]), sg, slen[k]);
    }
    for (size_t i = 0; i < nq; ++i) {
        bool seen = false;
        for (size_t j = 0; j < i; ++j) if (qs[j] == qs[i]) seen = true;
        if (!seen) ++nuniq;
    }
    pchie_hbs_key after;
    if (!pchie_anchor_load_key(kp, &after, &err)) { fprintf(stderr, "load after: %s\n", err); return 2; }
    const uint32_t next_q = after.next_q;
    pchie_hbs_key_free(&after);

    int maxtries = 0, nretried = 0;
    double maxdur = 0, sumdur = 0;
    for (int k = 0; k < total; ++k) {
        if (tries[k] > maxtries) maxtries = tries[k];
        if (tries[k] > 1) ++nretried;
        if (dur[k] > maxdur) maxdur = dur[k];
        sumdur += dur[k];
    }
    const int ev = atomic_load(&errors);
    printf("RESULT threads=%d per=%d total=%d signed=%zu errors=%d distinct_leaves=%zu next_q=%u all_verify=%d "
           "wall=%.2fs max_tries_used=%d messages_retried=%d mean_sign_s=%.3f max_sign_s=%.3f\n",
           threads, per, total, n, ev, nuniq, next_q, all_verify ? 1 : 0, wall, maxtries, nretried,
           n ? sumdur / (double)n : 0.0, maxdur);
    for (int k = 0; k < total; ++k)
        if (lasterr[k][0]) printf("FAIL msg=%d tries=%d err=\"%s\"\n", k, tries[k], lasterr[k]);
    const bool ok = ev == 0 && n == (size_t)total && nuniq == n && next_q == (uint32_t)n && all_verify;
    printf("VERDICT %s\n", ok ? "ALL-SIGNED-INVARIANTS-HOLD" : "FAILURES-OR-INVARIANT-BREAK");
    return ok ? 0 : 1;
}
