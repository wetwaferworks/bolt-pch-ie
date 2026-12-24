/* Bolt PCHIE (C port) - Gemma 4 runtime parity dump. parity/g4/ref/g4_ref_dump.cpp prints the same lines
 * from the original C++ runtime; the two outputs must be byte-identical.
 *   g4_dump MODEL THREADS [extra models to load...]
 * Sections: tokenizer (trusted, observation, BOS policy, decode), a 40-token run with a logit hash per step,
 * fork / fork_at / batched forks, the residual capture and a tail re-run, a linear-weight overlay, KV
 * pool counters and page checksums, keep_swa_history re-forking, and the load result of every extra file.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/g4_kernels.h"
#include "pchie_c/gemma4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pchie_g4_model M;
static pchie_thread_pool *POOL;
static int V;
static float *LG;

static void die(const pchie_err *e) {
    printf("ERROR %s\n", e->msg);
    exit(1);
}
static uint64_t hlog(const float *lg, int n) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (int i = 0; i < n; ++i) {
        uint32_t u;
        memcpy(&u, &lg[i], 4);
        h = pchie_hash_mix64(h, u);
    }
    return h;
}
static int argmax(const float *lg) {
    int best = 0;
    for (int v = 1; v < V; ++v)
        if (lg[v] > lg[best]) best = v;
    return best;
}
static void fwd(pchie_g4_branch *b, int32_t t, const char *tag, int step) {
    pchie_err e = {{0}};
    if (!pchie_g4_forward(&M, b, t, LG, POOL, &e)) die(&e);
    printf("%s %d tok=%d n_past=%u top=%d h=%016llx\n", tag, step, t, b->n_past, argmax(LG), (unsigned long long)hlog(LG, V));
}
static uint64_t lcg = 12345;
static int32_t rtok(void) {
    lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
    return (int32_t)((lcg >> 33) % (uint64_t)V);
}
static void print_ids(const char *tag, const pchie_ids *ids) {
    printf("%s (%zu):", tag, ids->n);
    for (size_t i = 0; i < ids->n; ++i) printf(" %d", ids->v[i]);
    printf("\n");
}
static uint16_t to_bf16(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    if ((u & 0x7FFFFFFFu) > 0x7F800000u) return (uint16_t)((u >> 16) | 0x40u);
    u += 0x7FFFu + ((u >> 16) & 1u);
    return (uint16_t)(u >> 16);
}
static void pool_stats(const char *tag, const pchie_kv_pool *p) {
    printf("%s live=%u cow=%llu viol=%llu\n", tag, pchie_kv_live_pages(p), (unsigned long long)p->cow_copies,
           (unsigned long long)p->overwrite_violations);
}
static void table_sums(const char *tag, const pchie_kv_pool *p, const pchie_kv_table *t) {
    printf("%s live=%u:", tag, pchie_kv_table_live(t));
    for (size_t i = 0; i < t->n; ++i)
        if (t->pages[i] >= 0) printf(" %zu:%016llx", i, (unsigned long long)pchie_kv_page_checksum(p, t->pages[i]));
    printf("\n");
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc < 3) {
        printf("usage: g4_dump MODEL THREADS [extra models...]\n");
        return 2;
    }
    pchie_err e = {{0}};
    pchie_g4_model_init(&M);
    if (!pchie_g4_model_load(&M, argv[1], &e)) die(&e);
    POOL = pchie_thread_pool_new(atoi(argv[2]));
    V = M.cfg.n_vocab;
    LG = (float *)malloc(sizeof(float) * (size_t)V * 2);
    const pchie_g4_config *C = &M.cfg;
    printf("cfg nl=%d d=%d ff=%d ple=%d v=%d hq=%d hkv=%d hd=%d/%d rot=%d/%d win=%d shared=%d nkv=%d\n", C->n_layer, C->d_model,
           C->d_ff, C->d_ple, C->n_vocab, C->n_head, C->n_head_kv, C->hd_global, C->hd_swa, C->n_rot_global, C->n_rot_swa,
           C->window, C->shared_kv, C->n_layer_kv);
    for (int l = 0; l < C->n_layer; ++l) printf("layer %d swa=%d src=%d slot=%d\n", l, C->is_swa[l], C->kv_source[l], C->pool_slot[l]);
    printf("digest %016llx\n", (unsigned long long)pchie_gguf_directory_digest(&M.gguf));
    printf("tok vocab=%zu specials=%zu bos=%d eos=%d add_bos=%d\n", pchie_g4_tok_vocab_size(&M.tok),
           pchie_g4_tok_special_count(&M.tok), M.tok.bos, M.tok.eos, M.tok.add_bos ? 1 : 0);
    /* ---- tokenizer */
    static const char *texts[] = {"", " ", "North", " North South", "the sky is blue", "Pickup Use East West",
                                  "<bos>Hi", " <bos>Hi", "<bos><bos>user", "<|turn>user\nkey<turn|>", "<mask> <mask>x",
                                  "\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80 \xF0\x9F", "xy er er", "[x] <unused0> <pad>",
                                  "\xFF\xFE abc", "a\nb\n\n", "<unk><eos>"};
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; ++i) {
        const size_t n = strlen(texts[i]);
        char tag[64];
        pchie_ids ids;
        pchie_ids_init(&ids);
        pchie_g4_tok_encode(&M.tok, texts[i], n, true, &ids);
        snprintf(tag, sizeof tag, "enc %zu trusted", i);
        print_ids(tag, &ids);
        ids.n = 0;
        pchie_g4_tok_encode(&M.tok, texts[i], n, false, &ids);
        snprintf(tag, sizeof tag, "enc %zu observe", i);
        print_ids(tag, &ids);
        ids.n = 0;
        pchie_g4_tok_encode_with_bos(&M.tok, texts[i], n, &ids);
        snprintf(tag, sizeof tag, "enc %zu with_bos", i);
        print_ids(tag, &ids);
        pchie_ids_free(&ids);
    }
    {
        uint64_t h = PCHIE_FNV_OFFSET;
        pchie_buf d;
        pchie_buf_init(&d);
        for (int id = -2; id < V + 2; ++id) {
            d.len = 0;
            pchie_g4_tok_decode(&M.tok, id, &d);
            h = pchie_hash_mix64(h, d.len);
            for (size_t i = 0; i < d.len; ++i) h = pchie_hash_mix64(h, d.data[i]);
            h = pchie_hash_mix64(h, pchie_g4_tok_is_special(&M.tok, id) ? 1 : 0);
        }
        pchie_buf_free(&d);
        printf("decode+special hash %016llx\n", (unsigned long long)h);
    }
    /* ---- a run, forks and batches. The cache keeps swa history (keep_swa_history=true) so the
     * fork_at(12) block below forks back over retained history. With trimming on, the swa pages
     * covering positions 0 to 31 are gone by position 40 and the child's forwards read recycled
     * page content (the defect behind register claim T1-G4; this block re-based on a keep_swa
     * cache under JD's adjudication, option (a), 2026-12-22). */
    if (!pchie_g4_init_cache(&M, 128, 8, true, &e)) die(&e);
    pchie_g4_branch a = pchie_g4_new_branch(), b, c, d, f, g, x2;
    for (int s = 0; s < 40; ++s) {
        fwd(&a, rtok(), "a", s);
        if (s == 19 && !pchie_g4_fork(&M, &a, &b, &e)) die(&e);
    }
    for (int s = 0; s < 10; ++s) fwd(&b, rtok(), "b", s);
    pool_stats("pool swa", &M.pool_swa);
    pool_stats("pool glob", &M.pool_glob);
    table_sums("a swa", &M.pool_swa, &a.swa);
    table_sums("a glob", &M.pool_glob, &a.glob);
    table_sums("b swa", &M.pool_swa, &b.swa);
    table_sums("b glob", &M.pool_glob, &b.glob);
    {
        const int32_t t0 = rtok(), t1 = rtok();
        if (!pchie_g4_fork(&M, &a, &c, &e) || !pchie_g4_fork(&M, &b, &d, &e)) die(&e);
        pchie_g4_branch *bs[2] = {&c, &d};
        const int32_t toks[2] = {t0, t1};
        if (!pchie_g4_forward_batch(&M, bs, toks, 2, LG, POOL, &e)) die(&e);
        const uint64_t h0 = hlog(LG, V), h1 = hlog(LG + V, V);
        printf("batch c=%016llx d=%016llx\n", (unsigned long long)h0, (unsigned long long)h1);
        if (!pchie_g4_fork(&M, &a, &f, &e) || !pchie_g4_fork(&M, &b, &g, &e)) die(&e);
        fwd(&f, t0, "single c", 0);
        printf("batch==single c %d\n", hlog(LG, V) == h0);
        fwd(&g, t1, "single d", 0);
        printf("batch==single d %d\n", hlog(LG, V) == h1);
        if (!pchie_g4_release(&M, &c, &e) || !pchie_g4_release(&M, &d, &e) || !pchie_g4_release(&M, &f, &e) ||
            !pchie_g4_release(&M, &g, &e))
            die(&e);
    }
    {
        pchie_g4_branch h;
        if (!pchie_g4_fork_at(&M, &a, 12, &h, &e)) die(&e);
        for (int s = 0; s < 6; ++s) fwd(&h, rtok(), "fork_at12", s);
        table_sums("fork_at12 glob", &M.pool_glob, &h.glob);
        if (!pchie_g4_release(&M, &h, &e)) die(&e);
    }
    pool_stats("pool swa", &M.pool_swa);
    pool_stats("pool glob", &M.pool_glob);
    /* ---- capture and the tail re-run (the hemispheres' trunk/tail split) */
    {
        const int D = C->d_model, NP = C->n_layer * C->d_ple, tail = C->n_layer - 1;
        float *cx = (float *)calloc((size_t)D, 4), *cp = (float *)calloc((size_t)NP, 4), *u = (float *)calloc((size_t)D, 4);
        if (!pchie_g4_fork(&M, &a, &x2, &e)) die(&e);
        pchie_g4_set_capture(&M, tail, cx, cp);
        fwd(&x2, rtok(), "capture", 0);
        pchie_g4_set_capture(&M, -1, NULL, NULL);
        const uint64_t full = hlog(LG, V);
        pchie_g4_branch view;
        if (!pchie_kv_table_copy(&view.swa, &x2.swa) || !pchie_kv_table_copy(&view.glob, &x2.glob)) return 1;
        view.n_past = x2.n_past - 1;
        for (int l = tail; l < C->n_layer; ++l)
            if (!pchie_g4_layer(&M, l, &view, cx, cp, POOL, &e)) die(&e);
        if (!pchie_g4_head_batch(&M, cx, 1, LG, POOL, &e)) die(&e);
        printf("tail h=%016llx same=%d\n", (unsigned long long)hlog(LG, V), hlog(LG, V) == full);
        pchie_kv_table_free(&view.swa);
        pchie_kv_table_free(&view.glob);
        free(cx);
        free(cp);
        free(u);
    }
    /* ---- a linear overlay: layer n-1 ffn_up as BF16 */
    {
        const int l = C->n_layer - 1;
        pchie_qtensor q, keep;
        if (!pchie_g4_linear(&M, l, PCHIE_G4_SLOT_UP, &q)) return 1;
        keep = q;
        const size_t n = (size_t)q.ne0 * q.ne1;
        float *row = (float *)malloc(sizeof(float) * (size_t)q.ne0);
        uint16_t *bf = (uint16_t *)malloc(2 * n);
        const size_t rb = q.type == 14 ? (size_t)q.ne0 / 256 * 210 : q.type == 12 ? (size_t)q.ne0 / 256 * 144 : (size_t)q.ne0 / 32 * 34;
        for (uint64_t r = 0; r < q.ne1; ++r) {
            const uint8_t *src = (const uint8_t *)q.data + r * rb;
            if (q.type == 14) pchie_dequant_q6_k_row((const pchie_block_q6_k *)(const void *)src, row, (int)q.ne0);
            else if (q.type == 12) pchie_dequant_q4_k_row((const pchie_block_q4_k *)(const void *)src, row, (int)q.ne0);
            else pchie_dequant_q8_0_row((const pchie_block_q8_0w *)(const void *)src, row, (int)q.ne0);
            for (uint64_t i = 0; i < q.ne0; ++i) bf[r * q.ne0 + i] = to_bf16(row[i]);
        }
        pchie_qtensor t = {bf, 30, q.ne0, q.ne1};
        printf("set_linear %d\n", pchie_g4_set_linear(&M, l, PCHIE_G4_SLOT_UP, &t, &e));
        pchie_qtensor bad = {bf, 30, q.ne0, q.ne1 + 1};
        printf("set_linear bad %d %s\n", pchie_g4_set_linear(&M, l, PCHIE_G4_SLOT_UP, &bad, &e), e.msg);
        printf("set_linear shared k %d %s\n", pchie_g4_set_linear(&M, l, PCHIE_G4_SLOT_K, &t, &e), e.msg);
        pchie_g4_branch o;
        if (!pchie_g4_fork(&M, &a, &o, &e)) die(&e);
        fwd(&o, 7, "overlay", 0);
        fwd(&o, 9, "overlay", 1);
        if (!pchie_g4_set_linear(&M, l, PCHIE_G4_SLOT_UP, &keep, &e)) die(&e);
        fwd(&o, 11, "restored", 2);
        if (!pchie_g4_release(&M, &o, &e)) die(&e);
        free(row);
        free(bf);
    }
    printf("embed bad %d\n", pchie_g4_forward(&M, &a, V, LG, POOL, &e));
    printf("embed bad msg %s n_past=%u\n", e.msg, a.n_past);
    if (!pchie_g4_release(&M, &a, &e) || !pchie_g4_release(&M, &b, &e) || !pchie_g4_release(&M, &x2, &e)) die(&e);
    pool_stats("pool swa end", &M.pool_swa);
    pool_stats("pool glob end", &M.pool_glob);
    /* ---- keep_swa_history: re-fork at an earlier position */
    {
        if (!pchie_g4_init_cache(&M, 64, 4, true, &e)) die(&e);
        pchie_g4_branch k = pchie_g4_new_branch(), r, z = pchie_g4_new_branch();
        int32_t seq[30];
        for (int s = 0; s < 30; ++s) seq[s] = rtok();
        for (int s = 0; s < 30; ++s) fwd(&k, seq[s], "hist", s);
        if (!pchie_g4_fork_at(&M, &k, 15, &r, &e)) die(&e);
        fwd(&r, seq[15], "refork15", 0);
        for (int s = 0; s < 16; ++s) fwd(&z, seq[s], "fresh", s);
        if (!pchie_g4_release(&M, &k, &e) || !pchie_g4_release(&M, &r, &e) || !pchie_g4_release(&M, &z, &e)) die(&e);
        pool_stats("hist swa end", &M.pool_swa);
    }
    /* ---- a small pool runs out */
    {
        if (!pchie_g4_init_cache(&M, 16, 1, false, &e)) die(&e);
        pchie_g4_branch s1 = pchie_g4_new_branch();
        int s = 0;
        for (; s < 200; ++s)
            if (!pchie_g4_forward(&M, &s1, rtok(), LG, POOL, &e)) break;
        printf("small pool stopped at %d: %s\n", s, e.msg);
        pchie_g4_release(&M, &s1, &e);
    }
    pchie_g4_model_free(&M);
    /* ---- load results */
    for (int i = 3; i < argc; ++i) {
        pchie_g4_model m2;
        pchie_g4_model_init(&m2);
        pchie_err e2 = {{0}};
        const bool ok = pchie_g4_model_load(&m2, argv[i], &e2);
        const char *base = strrchr(argv[i], '/');
        printf("load %s: %s\n", base ? base + 1 : argv[i], ok ? "OK" : e2.msg);
        pchie_g4_model_free(&m2);
    }
    pchie_thread_pool_free(POOL);
    free(LG);
    return 0;
}
