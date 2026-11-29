/* Bolt PCHIE (C port) - L1 curriculum (Multiplexor + Dividor) and the Little Nemo harness. Port of
 * tests/pchie_trace_curriculum_test.cpp (7227c05), same output. The draft answer key is provisional, unit-only,
 * never a golden; proposals stay off the official chain. --unit skips the real section, which loads the GGUF named
 * by PCHIE_MODEL (Little Nemo on the workstation; the tiny Gemma4 fixture on the box). */
#include "pchie_c/gguf.h"
#include "pchie_c/sha256.h"
#include "pchie_c/trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

/* std::filesystem::temp_directory_path() / "pchie_p5" / "P5_L1_DRAFT_ANSWER_KEY.txt" (POSIX order: TMPDIR, TMP,
 * TEMP, TEMPDIR, then /tmp). */
static const char *draft_key_path(void) {
    static char path[4096];
    const char *names[4] = {"TMPDIR", "TMP", "TEMP", "TEMPDIR"};
    const char *dir = NULL;
    for (int i = 0; i < 4 && !dir; ++i) {
        const char *v = getenv(names[i]);
        if (v && v[0]) dir = v;
    }
#ifdef _WIN32
    if (!dir) dir = ".";
    const char sep = '\\';
#else
    if (!dir) dir = "/tmp";
    const char sep = '/';
#endif
    char d[4096];
    size_t n = strlen(dir);
    while (n > 1 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) --n;
    /* length-checked joins: gcc 13 -Werror=format-truncation rejects snprintf into 4096 here */
    if (n + 1 + strlen("pchie_p5") + 1 > sizeof d) { fprintf(stderr, "temp dir path too long\n"); exit(1); }
    memcpy(d, dir, n);
    d[n] = sep;
    memcpy(d + n + 1, "pchie_p5", 9);
#ifdef _WIN32
    (void)_mkdir(d);
#else
    (void)mkdir(d, 0777);
#endif
    const char *key = "P5_L1_DRAFT_ANSWER_KEY.txt";
    const size_t dn = strlen(d), kn = strlen(key);
    if (dn + 1 + kn + 1 > sizeof path) { fprintf(stderr, "temp dir path too long\n"); exit(1); }
    memcpy(path, d, dn);
    path[dn] = sep;
    memcpy(path + dn + 1, key, kn + 1);
    return path;
}

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[TRACE-CURRICULUM] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
    fflush(stdout);
}
static bool collide8(const uint8_t *sha, uint64_t fnv) { return memcmp(&fnv, sha, 8) == 0; }

static void test_strength_reject(void) {
    check(pchie_trace_strength_ok(0) && pchie_trace_strength_ok(64) && !pchie_trace_strength_ok(-1) && !pchie_trace_strength_ok(65),
          "strengths 0..64 are valid; negatives and 65 are rejected");
    int out = 99;
    check(!pchie_dividor_evaluate(-1, &out) && !pchie_dividor_evaluate(65, &out), "Dividor rejects out-of-range input instead of clamping");
    check(pchie_dividor_evaluate(0, &out) && out == 0 && pchie_dividor_evaluate(5, &out) && out == 2,
          "Dividor still evaluates 0 -> 0 and 5 -> 2 inside the domain");
    int m = 99;
    check(!pchie_mux_evaluate(-1, 1, 1, &m) && !pchie_mux_evaluate(1, 1, 65, &m), "Multiplexor rejects any out-of-range port");
    check(pchie_mux_evaluate(7, 11, 1, &m) && m == 11, "east strength > 0 (any source) selects west");
}

static void test_dividor_facing_north(void) {
    int front = 99;
    check(pchie_dividor_evaluate_facing(PCHIE_FACE_NORTH, 5, 0, 0, 0, &front) && front == 2,
          "Dividor facing north halves BACK (south) to FRONT (north)");
    check(pchie_dividor_back_face(PCHIE_FACE_NORTH) == PCHIE_FACE_SOUTH && pchie_dividor_front_face(PCHIE_FACE_NORTH) == PCHIE_FACE_NORTH,
          "facing north => in=south (back), out=north (front)");
}

static void test_l1_curriculum_and_key(void) {
    size_t nt = 0;
    const pchie_trace_l1_task *tasks = pchie_trace_l1_tasks(&nt);
    int n_div = 0, n_mux = 0;
    bool goals_ok = nt > 0;
    for (size_t i = 0; i < nt; ++i) {
        const pchie_trace_l1_task *t = &tasks[i];
        if (t->facing != PCHIE_FACE_NORTH) goals_ok = false;
        if (t->goal < 0 || t->goal > 64) goals_ok = false;
        const pchie_trace_l1_answer *ans = pchie_trace_l1_answer_for(t->id);
        if (!ans) { goals_ok = false; continue; }
        if (strcmp(ans->component, PCHIE_DIVIDOR_NAME) == 0) ++n_div;
        if (strcmp(ans->component, PCHIE_MULTIPLEXOR_NAME) == 0) ++n_mux;
        pchie_trace_circuit right = pchie_trace_circuit_init();
        right.component = ans->component;
        right.facing = ans->facing;
        right.south = t->south;
        right.west = t->west;
        right.east = t->east;
        const pchie_trace_grade gok = pchie_trace_grade_against_key(&right, t);
        if (!gok.pass || gok.observed != t->goal) {
            printf("[TRACE-CURRICULUM] key circuit failed task=%s observed=%d goal=%d reason=%s\n", t->id, gok.observed, t->goal,
                   gok.reason ? gok.reason : "");
            goals_ok = false;
        }
        pchie_trace_circuit wrong = right;
        wrong.component = strcmp(ans->component, PCHIE_DIVIDOR_NAME) == 0 ? PCHIE_MULTIPLEXOR_NAME : PCHIE_DIVIDOR_NAME;
        const pchie_trace_grade gbad_out = pchie_trace_grade_circuit(&wrong, t->goal);
        const pchie_trace_grade gbad_key = pchie_trace_grade_against_key(&wrong, t);
        if (gbad_out.pass || gbad_key.pass) {
            printf("[TRACE-CURRICULUM] wrong component unexpectedly passed task=%s out=%d key=%d\n", t->id, (int)gbad_out.pass,
                   (int)gbad_key.pass);
            goals_ok = false;
        }
    }
    check(n_div >= 1 && n_mux >= 1, "L1 curriculum has Multiplexor and Dividor tasks");
    check(goals_ok, "each L1 task has a goal; key circuit PASSES, wrong component FAILS");
    const char *err = "";
    check(pchie_trace_l1_key_write_readable(draft_key_path(), &err) && !err[0], "draft answer key is emitted as a readable file for review");
    pchie_buf bytes;
    pchie_buf_init(&bytes);
    pchie_trace_l1_key_canonical(&bytes);
    uint8_t sha[32];
    pchie_sha256(bytes.data, bytes.len, sha);
    const uint64_t fnv = pchie_trace_l1_key_fnv();
    check(bytes.len > 0, "draft answer key has canonical bytes and SHA-256");
    if (collide8(sha, fnv)) printf("[TRACE-CURRICULUM] ALERT: FNV vs SHA disagreement FAILED on draft answer key -- report it immediately\n");
    check(!collide8(sha, fnv), "draft answer key: FNV != first 8 of SHA-256");
    printf("[TRACE-CURRICULUM] draft answer key path=%s\n", draft_key_path());
    char hx[65];
    for (int i = 0; i < 32; ++i) sprintf(hx + 2 * i, "%02x", sha[i]);
    printf("[TRACE-CURRICULUM] draft key sha256=%s fnv=0x%016llX (provisional, unit-only, never a golden)\n", hx, (unsigned long long)fnv);
    pchie_buf_free(&bytes);
}

static uint32_t live_pages(pchie_nemo_model *m) {
    return pchie_kv_live_pages(&m->g.pool_swa) + pchie_kv_live_pages(&m->g.pool_glob);
}
static void test_real_little_nemo(void) {
    size_t nt = 0;
    const pchie_trace_l1_task *tasks = pchie_trace_l1_tasks(&nt);
    static char path[4096];
    pchie_err perr = {{0}};
    if (!pchie_resolve_model_path(path, sizeof path, &perr)) fprintf(stderr, "%s\n", perr.msg);
    const char *te = getenv("PCHIE_THREADS"); /* model pool size (default 1); output is the same at every size */
    const int threads = te && atoi(te) > 0 ? atoi(te) : 1;
    pchie_nemo_model m;
    pchie_nemo_init(&m);
    pchie_err err = {{0}};
    if (!pchie_nemo_load(&m, path, threads, &err)) {
        check(false, "real-weight L1: NemotronModel::load(Little Nemo) succeeds");
        printf("[TRACE-CURRICULUM] load err: %s\n", err.msg);
        pchie_nemo_free(&m);
        return;
    }
    pchie_nemo_init_cache(&m, 128, 4, &err);
    const uint32_t live0 = live_pages(&m);
    pchie_trace_l1_result *a = calloc(nt, sizeof *a), *b = calloc(nt, sizeof *b);
    bool oka = true, okb = true, det = a && b;
    int pass_n = 0, fail_n = 0, gate_fail = 0;
    for (size_t i = 0; a && b && i < nt; ++i) {
        const pchie_trace_l1_task *t = &tasks[i];
        const char *e = "";
        if (!pchie_trace_l1_run(&m, t, &a[i], &e)) oka = false;
        if (!pchie_trace_l1_run(&m, t, &b[i], &e)) okb = false;
        if (a[i].grader.pass) ++pass_n;
        else ++fail_n;
        if (!a[i].gate_pass) ++gate_fail;
        const pchie_trace_l1_answer *key = pchie_trace_l1_answer_for(t->id);
        printf("[TRACE-CURRICULUM] Little Nemo task=%s proposed=%s gate=%d grade=%s observed=%d goal=%d key=%s\n", t->id,
               a[i].circuit.component ? a[i].circuit.component : "?", (int)a[i].gate_pass, a[i].grader.pass ? "PASS" : "FAIL",
               a[i].grader.observed, t->goal, key ? key->component : "?");
    }
    check(oka && okb, "real Little Nemo: every L1 task produced a proposal twice");
    for (size_t i = 0; det && i < nt; ++i) {
        if (strcmp(a[i].circuit.component ? a[i].circuit.component : "", b[i].circuit.component ? b[i].circuit.component : "") != 0)
            det = false;
        if (a[i].gate_pass != b[i].gate_pass || a[i].grader.pass != b[i].grader.pass) det = false;
    }
    check(det, "real Little Nemo: L1 proposals and grades are run-to-run deterministic");
    printf("[TRACE-CURRICULUM] Little Nemo L1 honest score: pass=%d fail=%d gate_reject=%d of %zu (not retuned)\n", pass_n, fail_n,
           gate_fail, nt);
    const uint32_t live_end = live_pages(&m);
    check(live_end == live0, "real Little Nemo: no KV page leak after L1 harness");
    printf("[TRACE-CURRICULUM] live_pages start=%u end=%u\n", live0, live_end);
    free(a);
    free(b);
    pchie_nemo_free(&m);
}

int main(int argc, char **argv) {
    const bool unit_only = argc > 1 && strcmp(argv[1], "--unit") == 0;
    printf("[TRACE-CURRICULUM] curriculum + draft answer key + Little Nemo harness (official chain untouched)\n");
    test_strength_reject();
    test_dividor_facing_north();
    test_l1_curriculum_and_key();
    if (!unit_only) test_real_little_nemo();
    printf("[TRACE-CURRICULUM] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
