/* Bolt PCHIE (C port) - NanoQuant block-reconstruction resume tests (tiny model, CPU).
 * C port of tests/pchie_nanoquant_recon_test.cpp: same cases and output lines. */
#include "pchie/pchie_nanoquant_recon.h"
#include "test_fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void join(char *out, size_t cap, const char *a, const char *b) {
    const size_t n = strlen(a);
    const int sep = n && a[n - 1] != '/' && a[n - 1] != '\\';
    const int w = snprintf(out, cap, "%s%s%s", a, sep ? "/" : "", b);
    if (w < 0 || (size_t)w >= cap) out[0] = 0; /* too long: an empty path fails to open */
}

static void tiny_cfg(pchie_nq_recon_config *c) {
    pchie_nq_recon_config_init(c);
    c->bits = 1.0f;
    c->admm_outer_iters = 16;
    c->admm_inner_iters = 3;
    c->seed = 7;
    c->samples = 4;
    c->seq = 4;
    c->nonfact_epochs = 1;
    c->fact_epochs = 1;
    c->model_epochs = 1;
    c->nonfact_batch = 2;
    c->fact_batch = 1;
    c->use_cuda = 0;
    c->pause_if_input_ms = 0;
    c->respect_gpu_busy = 0;
    c->stop_after_blocks = 0;
}

static int journal_completed(const char *dir) {
    char p[1024];
    join(p, sizeof p, dir, "journal.nqj");
    FILE *in = fopen(p, "rb");
    if (!in) return -1;
    char line[512];
    int completed = -1, kd = -1;
    while (fgets(line, sizeof line, in)) {
        if (strncmp(line, "completed ", 10) == 0) completed = atoi(line + 10);
        if (strncmp(line, "kd ", 3) == 0) kd = atoi(line + 3);
    }
    fclose(in);
    return (kd == 1) ? 100 + completed : completed;
}

static int same_file(const char *a, const char *b, const char *rel) {
    char pa[1024], pb[1024];
    join(pa, sizeof pa, a, rel);
    join(pb, sizeof pb, b, rel);
    size_t na = 0, nb = 0;
    unsigned char *xa = tf_read_all(pa, &na), *xb = tf_read_all(pb, &nb);
    CHECK(xa != NULL);
    CHECK(xb != NULL);
    const int eq = xa && xb && na == nb && memcmp(xa, xb, na) == 0;
    free(xa);
    free(xb);
    return eq;
}

static void test_kill_resume(void) {
    char root[1024], a[1024], b[1024];
    tf_test_root("pchie-nq-recon-test", root, sizeof root);
    join(a, sizeof a, root, "full");
    join(b, sizeof b, root, "killed");
    tf_rm_tree(a);
    tf_rm_tree(b);
    tf_make_dir(root);
    tf_make_dir(a);
    tf_make_dir(b);

    pchie_nq_recon_config cfg;
    tiny_cfg(&cfg);
    pchie_nq_recon_stats st;
    char err[PCHIE_NQ_ERROR_CAPACITY] = {0};

    const pchie_nq_recon_status fa = pchie_nq_recon_tiny(a, 2, 16, 32, 16, &cfg, &st, err, sizeof err);
    CHECK(fa == PCHIE_NQ_RECON_OK);
    CHECK(st.blocks == 2);
    CHECK(st.blocks_done_this_run == 2);
    CHECK(st.paused == 0);
    CHECK(journal_completed(a) == 102);

    cfg.stop_after_blocks = 1;
    const pchie_nq_recon_status fb = pchie_nq_recon_tiny(b, 2, 16, 32, 16, &cfg, &st, err, sizeof err);
    CHECK(fb == PCHIE_NQ_RECON_PAUSED);
    CHECK(st.blocks_done_this_run == 1);
    CHECK(journal_completed(b) == 1);

    cfg.stop_after_blocks = 0;
    const pchie_nq_recon_status fr = pchie_nq_recon_resume(b, &cfg, &st, err, sizeof err);
    if (fr != PCHIE_NQ_RECON_OK) printf("resume err: %s\n", err);
    CHECK(fr == PCHIE_NQ_RECON_OK);
    CHECK(st.blocks_already == 1);
    CHECK(st.blocks_done_this_run == 1);
    CHECK(journal_completed(b) == 102);

    /* Bit-identical journals and block checkpoints. */
    static const char *const rels[] = {"journal.nqj", "teacher.nqt", "calib.bin", "kd-final.nqk",
                                       "blocks/block-000.nqb", "blocks/block-001.nqb"};
    for (size_t i = 0; i < sizeof rels / sizeof rels[0]; ++i) CHECK(same_file(a, b, rels[i]));

    /* A second resume is a no-op and does not change the bits. */
    char jp[1024];
    join(jp, sizeof jp, b, "journal.nqj");
    size_t nb4 = 0, naf = 0;
    unsigned char *before = tf_read_all(jp, &nb4);
    CHECK(pchie_nq_recon_resume(b, &cfg, &st, err, sizeof err) == PCHIE_NQ_RECON_OK);
    unsigned char *after = tf_read_all(jp, &naf);
    CHECK(before && after && nb4 == naf && memcmp(before, after, nb4) == 0);
    free(before);
    free(after);

    /* Last-input and busy queries must not crash. */
    (void)pchie_nq_last_input_age_ms();
    char why[256];
    (void)pchie_nq_gpu_is_busy(why, sizeof why);
}

int main(void) {
    test_kill_resume();
    printf("pchie_nanoquant_recon_test: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
