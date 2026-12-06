/* pchie_playground - talk to a Tensor Pet for a whole sitting, and watch its state.
 *
 * The live loop on top of pet_session (pchie_c/pet_session.h): seat one U8 pack in both
 * hemispheres and the metacognate seat, bring the self home (from --self DIR, linking to
 * the previous sitting's head when there was one), then take one line at a time from a
 * script or stdin. Each line is one turn on the LEFT hemisphere (--right for the right):
 * remember the line, sample MEMORY through the seat, remember the reply, save, and show
 * the state the pillars hold. Every step is sealed in the harness journal.
 *
 * Honesty labels: the metacognate's compose is a passthrough stub (no child pack yet);
 * mood and emotion are only displayed, never derived here; needs are a TODO until JD
 * defines them. --stub swaps the Glimmer engine for a built-in deterministic stub that
 * has no model and no weights; everything it says is labelled as such.
 *
 * Lines: "/state" shows the state, "/verify" recomputes the journal, "/quit" ends.
 * Each live turn first checks free RAM (--min-free-mb, default 1536) and refuses the
 * turn when it is short. The process runs at below-normal priority (the engine child
 * inherits it); --affinity HEX pins it (children inherit that too).
 *
 * usage: pchie_playground --pack FILE.nq2 (--engine EXE --ckpt DIR | --stub)
 *          [--self DIR] [--script FILE] [--journal FILE.jsonl] [--threads N] [--gen N]
 *          [--history N] [--right] [--affinity HEX] [--min-free-mb N]
 * Co-implementation: JD and Master Chief. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _FILE_OFFSET_BITS 64
#include "pchie_c/common.h"
#include "pchie_c/glimmer_process.h"
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#endif

static const char PERSONA[] = "You are a small, friendly Tensor Pet. Reply in one short sentence.";

static bool meta_compose(void *self, const char *query, const pchie_rec_reading *l, const pchie_rec_reading *r,
                         pchie_buf *answer, pchie_err *err) {
    (void)self, (void)query, (void)r, (void)err;
    return pchie_buf_append(answer, l->text.data, l->text.len);
}
static const char *meta_name(const void *self) {
    (void)self;
    return "metacognate-passthrough (stub, no weights)";
}
static const pchie_metacognate_ops meta_ops = {meta_compose, meta_name, NULL};

/* ---- the built-in stub: no model, no weights, a deterministic line from the sample ---- */
typedef struct {
    char label[48];
    int swaps;
} stub_t;
static bool stub_swap(void *self, pchie_err *err) {
    (void)err;
    ++((stub_t *)self)->swaps;
    return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self, (void)feed, (void)out;
    if (err) pchie_err_set(err, "stub: feeds are not used here");
    return false;
}
static bool stub_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                                  pchie_err *err) {
    stub_t *st = self;
    (void)err;
    uint8_t d[32];
    char hx[65];
    pchie_sha256(sample, len, d);
    pchie_pet_hex(d, 8, hx);
    pchie_rec_reading_free(out);
    pchie_rec_reading_init(out);
    if (!pchie_buf_printf(&out->text, "[stub, no model] read pillar %d: %zu bytes, sample %s, swap %d", pillar, len, hx,
                          st->swaps))
        return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}
static const char *stub_name(const void *self) { return ((const stub_t *)self)->label; }
static void stub_destroy(void *self) { free(self); }
static bool stub_load_pack(void *self, const char *path, pchie_err *err) {
    (void)self;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "stub: cannot open %s", path);
        return false;
    }
    fclose(f);
    return true;
}
static const pchie_rec_interp_ops stub_ops = {stub_swap, stub_interpret, stub_interpret_sample, stub_name, stub_destroy,
                                              stub_load_pack};
static pchie_rec_interpreter make_stub(const char *label) {
    stub_t *st = calloc(1, sizeof *st);
    if (st) snprintf(st->label, sizeof st->label, "%s", label);
    return (pchie_rec_interpreter){&stub_ops, st};
}

static double now_s(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Free physical memory in MB, or -1 when the platform cannot say. */
static long long free_mb(void) {
#if defined(_WIN32)
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m)) return (long long)(m.ullAvailPhys >> 20);
#endif
    return -1;
}

static void be_polite(const char *affinity) {
#if defined(_WIN32)
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    if (affinity) {
        const unsigned long long mask = strtoull(affinity, NULL, 16);
        if (mask && !SetProcessAffinityMask(GetCurrentProcess(), (DWORD_PTR)mask))
            fprintf(stderr, "pchie_playground: could not set affinity %s; continuing unpinned\n", affinity);
    }
#else
    (void)affinity;
#endif
}

static int fail(const char *what, const pchie_err *err) {
    fprintf(stderr, "pchie_playground: %s: %s\n", what, err && err->msg[0] ? err->msg : "failed");
    return 1;
}

int main(int argc, char **argv) {
    const char *engine = NULL, *ckpt = NULL, *pack = NULL, *self_dir = NULL, *script = NULL, *journal_out = NULL,
               *affinity = NULL;
    int threads = 4, gen = 16, history = 4, stub = 0, side = PCHIE_IV_LEFT;
    long long min_free = 1536;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--engine") && v) engine = argv[++i];
        else if (!strcmp(a, "--ckpt") && v) ckpt = argv[++i];
        else if (!strcmp(a, "--pack") && v) pack = argv[++i];
        else if (!strcmp(a, "--self") && v) self_dir = argv[++i];
        else if (!strcmp(a, "--script") && v) script = argv[++i];
        else if (!strcmp(a, "--journal") && v) journal_out = argv[++i];
        else if (!strcmp(a, "--threads") && v) threads = atoi(argv[++i]);
        else if (!strcmp(a, "--gen") && v) gen = atoi(argv[++i]);
        else if (!strcmp(a, "--history") && v) history = atoi(argv[++i]);
        else if (!strcmp(a, "--affinity") && v) affinity = argv[++i];
        else if (!strcmp(a, "--min-free-mb") && v) min_free = atoll(argv[++i]);
        else if (!strcmp(a, "--stub")) stub = 1;
        else if (!strcmp(a, "--right")) side = PCHIE_IV_RIGHT;
        else {
            fprintf(stderr, "pchie_playground: unexpected argument %s\n", a);
            return 2;
        }
    }
    if (!pack || (!stub && (!engine || !ckpt)) || threads < 1 || gen < 1 || history < 1) {
        fprintf(stderr, "usage: pchie_playground --pack FILE.nq2 (--engine EXE --ckpt DIR | --stub) [--self DIR]"
                        " [--script FILE] [--journal FILE.jsonl] [--threads N] [--gen N] [--history N] [--right]"
                        " [--affinity HEX] [--min-free-mb N]\n");
        return 2;
    }
    be_polite(affinity);
    FILE *in = script ? fopen(script, "rb") : stdin;
    if (!in) {
        fprintf(stderr, "pchie_playground: cannot open the script %s\n", script);
        return 1;
    }
    pchie_err err;
    pchie_err_clear(&err);
    static pchie_glimmer_process left, right;
    pchie_rec_interpreter li, ri;
    if (stub) {
        printf("STUB MODE: the built-in stub has no model and no weights; its replies are labelled [stub, no model].\n");
        li = make_stub("stub-left (no model)");
        ri = make_stub("stub-right (no model)");
    } else {
        if (!pchie_glimmer_process_init(&left, engine, ckpt, PERSONA, "glimmer-left (NTSE nq2_glimmer_infer)", threads,
                                        gen, history, &err) ||
            !pchie_glimmer_process_init(&right, engine, ckpt, PERSONA, "glimmer-right (NTSE nq2_glimmer_infer)", threads,
                                        gen, history, &err))
            return fail("adapter", &err);
        li = pchie_glimmer_process_interpreter(&left);
        ri = pchie_glimmer_process_interpreter(&right);
    }
    pchie_metacognate meta = {&meta_ops, NULL};
    static pchie_pet_session ps;
    if (!pchie_pet_session_open(&ps, li, ri, meta, 8, &err)) return fail("harness", &err);
    printf("metacognate compose: %s\n", meta_name(NULL));
    printf("mood and emotion: displayed only, never derived here; needs: %s\n", PCHIE_PET_NEEDS_TODO);
    int rc = 0;
    pchie_pet_seating seat;
    const double t0 = now_s();
    if (!pchie_pet_session_seat(&ps, pack, stdout, &seat, &err)) {
        rc = fail("seating", &err);
        goto done;
    }
    printf("seated %s in all three seats in %.1f s (file sha256 %s)\n", pack, now_s() - t0, seat.file_hex);
    if (!pchie_pet_session_load_self(&ps, self_dir, PERSONA, &err)) {
        rc = fail("self", &err);
        goto done;
    }
    pchie_pet_state_print(pchie_pet_session_shown(&ps), stdout);
    char line[1024];
    while (fgets(line, sizeof line, in)) {
        size_t n = strlen(line);
        const bool whole = n && line[n - 1] == '\n';
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (!whole && !feof(in)) {
            int ch;
            while ((ch = fgetc(in)) != EOF && ch != '\n') {}
            printf("(refused: that line is longer than %d bytes; nothing was remembered)\n", PCHIE_PET_LINE_CAP);
            continue;
        }
        if (!n) continue;
        if (!strcmp(line, "/quit")) break;
        if (!strcmp(line, "/state")) {
            pchie_pet_state_print(pchie_pet_session_shown(&ps), stdout);
            continue;
        }
        if (!strcmp(line, "/verify")) {
            printf("journal recompute: %s\n", pchie_pet_session_verify(&ps) ? "matches the live head" : "MISMATCH");
            continue;
        }
        if (!stub) {
            const long long fm = free_mb();
            if (fm >= 0 && fm < min_free) {
                printf("(refused: only %lld MB of RAM free, under %lld MB; nothing was remembered)\n", fm, min_free);
                continue;
            }
        }
        printf("you> %s\n", line);
        pchie_buf reply;
        pchie_buf_init(&reply);
        pchie_err_clear(&err);
        const size_t mem_before = pchie_pillars_count(ps.pp, PCHIE_PILLAR_MEMORY);
        const double ts = now_s();
        const bool ok = pchie_pet_session_turn(&ps, side, line, &reply, &err);
        const double dt = now_s() - ts;
        if (ok) printf("pet> %s\n     (%.1f s, %s hemisphere)\n", pchie_buf_cstr(&reply) ? pchie_buf_cstr(&reply) : "", dt,
                       side == PCHIE_IV_LEFT ? "left" : "right");
        else if (pchie_pillars_count(ps.pp, PCHIE_PILLAR_MEMORY) == mem_before)
            printf("(refused: %s; nothing was remembered)\n", err.msg);
        else printf("(no reply: %s; your line stays remembered and sealed)\n", err.msg);
        pchie_buf_free(&reply);
        if (ok || pchie_pillars_count(ps.pp, PCHIE_PILLAR_MEMORY) != mem_before)
            pchie_pet_state_print(pchie_pet_session_shown(&ps), stdout);
    }
    printf("journal recompute: %s\n", pchie_pet_session_verify(&ps) ? "matches the live head" : "MISMATCH");
    if (journal_out) {
        if (pchie_pet_session_write_journal(&ps, journal_out, &err)) printf("journal written: %s\n", journal_out);
        else rc = fail("journal", &err);
    }
done:
    pchie_pet_session_close(&ps);
    if (!stub) {
        pchie_glimmer_process_free(&left);
        pchie_glimmer_process_free(&right);
    }
    if (script) fclose(in);
    return rc;
}