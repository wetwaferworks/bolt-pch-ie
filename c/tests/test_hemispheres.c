/* The hemispheres in PCHIE (C port of tests/pchie_hemispheres_test.cpp, check for check):
 * verdicts (the same numbers as Mjolnir's test_hemi), the Q16 distribution, MJHEMI2 (round
 * trip, bit flips, truncation, resealed bad fields, order), the grid-maze world and its answer
 * key, tensor names and BF16 rounding, starting Mjolnir without a shell, path checks, and
 * ternary files bound to the manifest's SHA-256. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi.h"
#include "pchie_c/hemi_set.h"
#include "pchie_c/hemi_spawn.h"
#include "pchie_c/hemi_world.h"
#include "pchie_c/sha256.h"
#include "pchie_c/ternary_folder.h"
#include "test_util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

static void probs4(uint16_t *p, uint16_t a, uint16_t b, uint16_t c, uint16_t d) {
    memset(p, 0, PCHIE_HEMI_MAX_ACTIONS * sizeof p[0]);
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
}

static void test_judge(void) {
    uint16_t p[PCHIE_HEMI_MAX_ACTIONS];
    probs4(p, 40000, 20000, 5535, 0);
    CHECK(pchie_hemi_pick(p, 4, 0xF) == 0u);
    CHECK(pchie_hemi_pick(p, 4, 0xE) == 1u);
    CHECK(pchie_hemi_pick(p, 4, 0x0) == PCHIE_HEMI_MAX_ACTIONS);
    pchie_hemi_verdict v = pchie_hemi_judge(p, 4, 0xF, 0);
    CHECK(v.reason == PCHIE_REASON_AGREE && v.choice == 0);
    CHECK(v.score_bp == (int16_t)((20000 * 10000) / 65535));
    CHECK(v.confidence_bp == (uint16_t)((20000 * 10000) / 65535));
    v = pchie_hemi_judge(p, 4, 0xF, 2);
    CHECK(v.reason == PCHIE_REASON_PREFER_OTHER && v.choice == 0 && v.score_bp < 0);
    v = pchie_hemi_judge(p, 4, 0xB, 2);
    CHECK(v.reason == PCHIE_REASON_ILLEGAL && v.score_bp == -10000);
    probs4(p, 33000, 32535, 0, 0);
    v = pchie_hemi_judge(p, 4, 0xF, 1);
    CHECK(v.reason == PCHIE_REASON_UNSURE && v.choice == 0);
    probs4(p, 30000, 30000, 5535, 0);
    CHECK(pchie_hemi_pick(p, 4, 0xF) == 0u);
}

static void test_q16(void) {
    const float lg[6] = {1.0f, 2.0f, -3.0f, 0.5f, 7.0f, 2.0f};
    uint16_t p[PCHIE_HEMI_MAX_ACTIONS];
    CHECK(pchie_hemi_to_q16(lg, 6, 0x2F, p)); /* move 4 illegal */
    uint32_t sum = 0;
    for (uint32_t a = 0; a < PCHIE_HEMI_MAX_ACTIONS; ++a) sum += p[a];
    CHECK(sum == PCHIE_HEMI_PROB_ONE && p[4] == 0 && p[6] == 0);
    CHECK(pchie_hemi_pick(p, 6, 0x2F) == 1u); /* 1 and 5 tie at 2.0; the remainder goes to the first */
    CHECK(p[1] >= p[5]);
    CHECK(!pchie_hemi_to_q16(lg, 6, 0, p));
    float bad[6] = {0, 0, 0, 0, 0, 0};
    bad[2] = NAN;
    CHECK(!pchie_hemi_to_q16(bad, 6, 0x3F, p));
    CHECK(pchie_hemi_to_q16(bad, 6, 0x3B, p)); /* the NaN is on an illegal move: ignored */
}

static void sample(uint32_t n, pchie_hemi_set *s) {
    pchie_hemi_header h;
    pchie_hemi_header_default(&h);
    h.round = 7; h.pass = 2; h.purpose = PCHIE_PURPOSE_HOLDOUT; h.actor_side = PCHIE_SIDE_RIGHT; h.world = PCHIE_WORLD_GRID_MAZE;
    h.n_features = 8; h.n_actions = 4; h.seed = 0x0123456789ABCDEFull;
    memset(h.actor, 0xA1, sizeof h.actor);
    memset(h.observer, 0xB2, sizeof h.observer);
    pchie_hemi_set_init(s, &h);
    pchie_err err;
    for (uint32_t i = 0; i < n; ++i) {
        pchie_hemi_record r;
        pchie_hemi_record_default(&r);
        r.episode = i / 3; r.step = (uint16_t)(i % 3);
        for (uint32_t f = 0; f < 8; ++f) r.features[f] = (int8_t)((int)(i * 7 + f * 13) - 100);
        probs4(r.actor_probs, (uint16_t)(30000 + i), 20000, (uint16_t)(15535 - i), 0);
        probs4(r.watcher_probs, 10000, 50000, 5535, 0);
        r.actor_move = 0;
        r.verdict = pchie_hemi_judge(r.watcher_probs, 4, 0xF, 0);
        r.grade = i % 3 == 2 ? PCHIE_GRADE_NOT_YET : PCHIE_GRADE_CLEARED;
        CHECK(pchie_hemi_set_add(s, &r, &err));
    }
}

static void reseal(uint8_t *b, size_t n) { pchie_sha256(b, n - PCHIE_HEMI_TRAILER_BYTES, b + n - PCHIE_HEMI_TRAILER_BYTES); }

static bool parse_copy_fails(const uint8_t *b, size_t n, pchie_hemi_set *t, pchie_err *err) {
    return !pchie_hemi_set_parse(b, n, t, err);
}

static void test_format(void) {
    pchie_hemi_set s, t;
    sample(30, &s);
    pchie_hemi_set_init(&t, NULL);
    pchie_buf b, b2;
    pchie_buf_init(&b);
    pchie_buf_init(&b2);
    if (!pchie_hemi_set_encode(&s, &b)) { printf("FAIL: encode\n"); ++g_fail; return; }
    CHECK(b.len == PCHIE_HEMI_HEADER_BYTES + 30u * (PCHIE_HEMI_RECORD_FIXED + 8 + 16) + PCHIE_HEMI_TRAILER_BYTES);
    pchie_err err;
    CHECK(pchie_hemi_set_parse(b.data, b.len, &t, &err));
    CHECK(t.n == 30 && t.h.round == 7 && t.h.purpose == PCHIE_PURPOSE_HOLDOUT && t.h.seed == 0x0123456789ABCDEFull);
    CHECK(pchie_hemi_set_encode(&t, &b2) && b2.len == b.len && memcmp(b2.data, b.data, b.len) == 0);
    const pchie_hemi_tally ty = pchie_hemi_set_tally(&t);
    CHECK(ty.steps == 30 && ty.cleared == 20 && ty.not_yet == 10 && ty.agree_right == 0 && ty.object_wrong == 20 &&
          ty.object_right == 10);
    /* every single bit flip is caught (by the seal, or by the checks for the seal's own bytes) */
    uint32_t caught = 0, flips = 0;
    uint8_t *c = (uint8_t *)malloc(b.len);
    for (size_t i = 0; i < b.len; i += 7)
        for (int bit = 0; bit < 8; bit += 3) {
            memcpy(c, b.data, b.len);
            c[i] ^= (uint8_t)(1u << bit);
            ++flips;
            caught += parse_copy_fails(c, b.len, &t, &err);
        }
    CHECK(caught == flips);
    const size_t cuts[] = {0, 10, 127, 159, b.len - 1};
    for (size_t k = 0; k < sizeof cuts / sizeof cuts[0]; ++k) CHECK(!pchie_hemi_set_parse(b.data, cuts[k], &t, &err));
    /* resealed but wrong: each field out of range is still refused */
    const struct { size_t at; uint8_t v; } bad[] = {
        {16, 3}, {17, 2}, {18, 0}, {18, 4}, {19, 0}, {19, 65}, {20, 1}, {20, 17}, {21, 0}, {21, 3}, {22, 1}, {100, 99}, {110, 1},
        {PCHIE_HEMI_HEADER_BYTES + 6, 4}, {PCHIE_HEMI_HEADER_BYTES + 7, 0}, {PCHIE_HEMI_HEADER_BYTES + 7, 4},
        {PCHIE_HEMI_HEADER_BYTES + 8, 9}, {PCHIE_HEMI_HEADER_BYTES + 9, 5}};
    for (size_t k = 0; k < sizeof bad / sizeof bad[0]; ++k) {
        memcpy(c, b.data, b.len);
        c[bad[k].at] = bad[k].v;
        reseal(c, b.len);
        CHECK(!pchie_hemi_set_parse(c, b.len, &t, &err));
    }
    { /* a probability that breaks the sum */
        memcpy(c, b.data, b.len);
        c[PCHIE_HEMI_HEADER_BYTES + PCHIE_HEMI_RECORD_FIXED + 8] ^= 0x40;
        reseal(c, b.len);
        CHECK(!pchie_hemi_set_parse(c, b.len, &t, &err));
    }
    { /* records out of order */
        memcpy(c, b.data, b.len);
        const size_t rb = PCHIE_HEMI_RECORD_FIXED + 8 + 16;
        c[PCHIE_HEMI_HEADER_BYTES + rb + 4] = 0; /* record 1 (episode 0, step 1) -> step 0, same as record 0 */
        reseal(c, b.len);
        CHECK(!pchie_hemi_set_parse(c, b.len, &t, &err));
    }
    free(c);
    const pchie_hemi_record r = s.r[s.n - 1];
    pchie_hemi_set u;
    pchie_hemi_set_init(&u, NULL);
    pchie_hemi_set_copy(&u, &s);
    CHECK(!pchie_hemi_set_add(&u, &r, &err)); /* same (episode, step) */
    pchie_hemi_set_free(&u);
    pchie_hemi_set_free(&s);
    pchie_hemi_set_free(&t);
    pchie_buf_free(&b);
    pchie_buf_free(&b2);
}

static void test_world(void) {
    uint32_t mazes = 0, states = 0, every_key_move_clears = 1, some_fail = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        pchie_maze g;
        pchie_maze_init(&g);
        pchie_maze_generate(&g, seed * 7919, 7, 7);
        pchie_maze_list path;
        pchie_grid_guided_states(&g, &path);
        if (path.n == 0) { pchie_maze_free(&g); continue; }
        ++mazes;
        pchie_action_list key;
        pchie_oracle_shortest_path(&g, &key);
        CHECK(key.n == path.n);
        for (size_t k = 0; k < path.n; ++k) {
            ++states;
            const uint32_t legal = pchie_grid_legal_mask(&path.v[k]);
            const uint32_t m = (uint32_t)((int32_t)key.v[k] - (int32_t)PCHIE_ACT_NORTH);
            CHECK(m < PCHIE_GRID_ACTIONS && (legal & (1u << m)));
            every_key_move_clears &= pchie_grid_grade(&path.v[k], m) == PCHIE_GRADE_CLEARED;
            for (uint32_t a = 0; a < PCHIE_GRID_ACTIONS; ++a) some_fail += pchie_grid_grade(&path.v[k], a) == PCHIE_GRADE_NOT_YET;
            int8_t f[PCHIE_GRID_FEATURES];
            pchie_grid_features(&path.v[k], f);
            CHECK(f[2] == 0 || f[2] == 64);
            pchie_buf d;
            pchie_buf_init(&d);
            CHECK(pchie_grid_describe(&path.v[k], &d) && d.len > 0);
            pchie_buf_free(&d);
        }
        pchie_action_list_free(&key);
        pchie_maze_list_free(&path);
        pchie_maze_free(&g);
    }
    printf("grid world: %u mazes, %u states\n", mazes, states);
    CHECK(mazes >= 20 && states > 100);
    CHECK(every_key_move_clears == 1);
    CHECK(some_fail > states);
    pchie_maze g5;
    pchie_maze_init(&g5);
    pchie_maze_generate(&g5, 5, 7, 7);
    CHECK(pchie_grid_grade(&g5, 99) == PCHIE_GRADE_NOT_YET);
    pchie_maze_free(&g5);
}

static bool pn(const char *s, int *l, int *sl) { return pchie_gemma4_parse_name(s, strlen(s), l, sl); }

static void test_names(void) {
    int l = -1, s = -1;
    CHECK(pn("model.language_model.layers.38.mlp.up_proj.weight", &l, &s) && l == 38 && s == 5);
    CHECK(pn("model.language_model.layers.0.self_attn.q_proj.weight", &l, &s) && l == 0 && s == 0);
    CHECK(pn("model.language_model.layers.41.per_layer_projection.weight", &l, &s) && s == 8);
    CHECK(!pn("model.language_model.layers.038.mlp.up_proj.weight", &l, &s));
    CHECK(!pn("model.language_model.layers..mlp.up_proj.weight", &l, &s));
    CHECK(!pn("model.language_model.layers.3.mlp.up_proj.bias", &l, &s));
    CHECK(!pn("model.language_model.layers.99999.mlp.up_proj.weight", &l, &s));
    CHECK(!pn("blk.3.ffn_up.weight", &l, &s));
    CHECK(pchie_to_bf16(1.0f) == 0x3F80 && pchie_from_bf16(0x3F80) == 1.0f);
    CHECK(pchie_to_bf16(1.00390625f) == 0x3F80); /* halfway, rounds to even */
    CHECK(pchie_to_bf16(1.01171875f) == 0x3F82); /* halfway, rounds to even (up) */
    CHECK(isnan(pchie_from_bf16(pchie_to_bf16(NAN))));
    CHECK(pchie_from_bf16(pchie_to_bf16(-2.5f)) == -2.5f);
}

/* ---- review of 19 November 2026: no shell, checked paths, ternary files bound by SHA-256 ---- */

static void sha_hex(const char *bytes, size_t n, char out[65]) {
    uint8_t d[32];
    pchie_sha256(bytes, n, d);
    pchie_hex(d, 32, out);
}

static bool wide_eq(const uint16_t *w, size_t wn, const char *ascii) {
    const size_t n = strlen(ascii);
    if (n != wn) return false;
    for (size_t i = 0; i < n; ++i)
        if (w[i] != (uint16_t)(unsigned char)ascii[i]) return false;
    return true;
}

/* Arguments that a shell would act on must arrive in the child exactly as sent. */
static void test_spawn(const char *self) {
    uint16_t *cl = NULL;
    size_t cn = 0;
    {
        const char *av[] = {"C:\\a b\\mj_hemi.exe", "x\"y", "trail\\", "a\\\"b", ""};
        const bool ok = pchie_windows_command_line(av, 5, &cl, &cn);
        CHECK(wide_eq(cl, cn, "\"C:\\a b\\mj_hemi.exe\" \"x\\\"y\" \"trail\\\\\" \"a\\\\\\\"b\" \"\""));
        CHECK(ok);
        free(cl);
    }
    {
        const char *av[] = {"bad\xff"};
        const bool ok = pchie_windows_command_line(av, 1, &cl, &cn);
        free(cl);
        CHECK(!ok);
    }
    CHECK(pchie_run_program(NULL, 0) == 127);
    {
        const char *av[] = {"/no/such/program-for-the-hemispheres"};
        CHECK(pchie_run_program(av, 1) == 127);
    }
    if (!self) { printf("spawn: no test program path given, child round trip skipped\n"); return; }
    char dir[1024], out[1100], canary[1100];
    tu_temp_dir("pchie-c-hemi-spawn-test", dir, sizeof dir);
    snprintf(out, sizeof out, "%s/args.txt", dir);
    snprintf(canary, sizeof canary, "%s/canary", dir);
    char t6[1200], t7[1200], t8[1200], t9[1200];
    snprintf(t6, sizeof t6, "& echo x > %s", canary);
    snprintf(t7, sizeof t7, "| echo x > %s", canary);
    snprintf(t8, sizeof t8, "; echo x > %s", canary);
    snprintf(t9, sizeof t9, "$(echo x > %s)", canary);
    const char *tricky[] = {"plain", "two words", "quote \" inside", "\"", "trailing back\\", "back\\\"quote", t6, t7, t8, t9,
                            "`echo x`", "%PATH%", "'single'", "", "caf\xc3\xa9 \xf0\x9f\x98\x80"};
    const size_t nt = sizeof tricky / sizeof tricky[0];
    const char *argv[3 + 15];
    argv[0] = self;
    argv[1] = "--echo-args";
    argv[2] = out;
    for (size_t i = 0; i < nt; ++i) argv[3 + i] = tricky[i];
    CHECK(pchie_run_program(argv, 3 + nt) == 0);
    FILE *f = fopen(out, "rb");
    CHECK(f != NULL);
    size_t got = 0;
    bool same = true;
    if (f) {
        unsigned len;
        while (fscanf(f, "%u:", &len) == 1) {
            char *s = (char *)malloc(len + 1);
            if (!s) break;
            if (len && fread(s, 1, len, f) != len) { free(s); break; }
            s[len] = 0;
            fgetc(f); /* the newline */
            if (got >= nt || strlen(tricky[got]) != len || memcmp(tricky[got], s, len) != 0) same = false;
            ++got;
            free(s);
        }
        fclose(f);
    }
    CHECK(same && got == nt);
    CHECK(!tu_exists(canary));
    {
        const char *av[] = {self, "--exit", "3"};
        CHECK(pchie_run_program(av, 3) == 3);
    }
    tu_remove_dir(dir);
}

static bool po(const char *p, pchie_err *why) { return pchie_path_ok(p, strlen(p), why); }

static void test_paths(void) {
    pchie_err why;
    CHECK(po("D:\\scratch\\hemi-runs-2026-11-19\\real e4b & more", &why));
    CHECK(po("/tmp/caf\xc3\xa9", &why));
    CHECK(!po("", &why));
    CHECK(!po("a\nb", &why));
    CHECK(!po("a\rb", &why));
    CHECK(!pchie_path_ok("a\0b", 3, &why));
    CHECK(!po("x\" & calc & \"", &why));
    CHECK(!po("a|b", &why));
    CHECK(!po("a<b", &why));
    CHECK(!po("a>b", &why));
    CHECK(!po("what?", &why));
    CHECK(!po("star*", &why));
    CHECK(!po("bad\xff", &why));
    char big[1026];
    memset(big, 'a', 1025);
    big[1025] = 0;
    CHECK(!po(big, &why));
}

static bool manifest(const char *dir, const char *head, const char *body) {
    char p[1200];
    snprintf(p, sizeof p, "%s/manifest.tsv", dir);
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_buf_append_str(&b, head);
    pchie_buf_append_str(&b, body);
    const bool ok = tu_write_bytes(p, b.data, b.len);
    pchie_buf_free(&b);
    return ok;
}

static void test_ternary_folder(void) {
    char dir[1024], pa[1200], pb[1200];
    tu_temp_dir("pchie-c-hemi-ternary-test", dir, sizeof dir);
    const char *a = "PTN1 pretend tensor a", *b = "PTN1 pretend tensor b, a little longer";
    snprintf(pa, sizeof pa, "%s/0000_a.ptn", dir);
    snprintf(pb, sizeof pb, "%s/0001_b.ptn", dir);
    CHECK(tu_write_str(pa, a) && tu_write_str(pb, b));
    const char *head = "index\tname\trows\tsha256\tfile\n";
    char sa[65], sb[65], good[512];
    sha_hex(a, strlen(a), sa);
    sha_hex(b, strlen(b), sb);
    snprintf(good, sizeof good, "0000\ta\t1\t%s\t0000_a.ptn\n0001\tb\t1\t%s\t0001_b.ptn\r\n", sa, sb);
    pchie_ternary_folder tf;
    pchie_ternary_folder_init(&tf);
    pchie_err err;
    pchie_buf bytes;
    pchie_buf_init(&bytes);
    CHECK(manifest(dir, head, good));
    CHECK(pchie_ternary_folder_open(&tf, dir, &err));
    {
        char whole[1024], hs[65];
        snprintf(whole, sizeof whole, "%s%s", head, good);
        sha_hex(whole, strlen(whole), hs);
        CHECK(tf.n == 2 && strcmp(tf.manifest_sha256, hs) == 0);
    }
    CHECK(pchie_ternary_folder_read_verified(&tf, "a", 1 << 20, &bytes, &err) && bytes.len == strlen(a) && memcmp(bytes.data, a, bytes.len) == 0);
    CHECK(pchie_ternary_folder_read_verified(&tf, "b", 1 << 20, &bytes, &err));
    CHECK(!pchie_ternary_folder_read_verified(&tf, "c", 1 << 20, &bytes, &err));
    CHECK(!pchie_ternary_folder_read_verified(&tf, "b", 8, &bytes, &err) && bytes.len == 0); /* larger than allowed */
    /* a file swapped after the manifest was written: same length, one byte different */
    char a2[64];
    strcpy(a2, a);
    a2[5] ^= 1;
    CHECK(tu_write_str(pa, a2));
    CHECK(!pchie_ternary_folder_read_verified(&tf, "a", 1 << 20, &bytes, &err) && bytes.len == 0);
    CHECK(strstr(err.msg, "SHA-256 differs") != NULL);
    CHECK(tu_write_str(pa, a));
    /* manifests that must be refused */
    char bad[9][400], upper[65];
    memset(upper, 'A', 64);
    upper[64] = 0;
    snprintf(bad[0], sizeof bad[0], "0000\ta\t1\t%s\t../0000_a.ptn\n", sa);
    snprintf(bad[1], sizeof bad[1], "0000\ta\t1\t%s\tsub/0000_a.ptn\n", sa);
    snprintf(bad[2], sizeof bad[2], "0000\ta\t1\t%s\tC:0000_a.ptn\n", sa);
    snprintf(bad[3], sizeof bad[3], "0000\ta\t1\t%s\t\n", sa);
    snprintf(bad[4], sizeof bad[4], "0000\ta\t1\tnot-a-sha\t0000_a.ptn\n");
    snprintf(bad[5], sizeof bad[5], "0000\ta\t1\t%s\t0000_a.ptn\n", upper);
    snprintf(bad[6], sizeof bad[6], "0000\ta\t1\t%s\n", sa);
    snprintf(bad[7], sizeof bad[7], "0000\ta\t1\t%s\t0000_a.ptn\n0001\ta\t1\t%s\t0000_a.ptn\n", sa, sa);
    bad[8][0] = 0;
    for (size_t k = 0; k < 9; ++k) {
        CHECK(manifest(dir, head, bad[k]));
        CHECK(!pchie_ternary_folder_open(&tf, dir, &err));
    }
    {
        char p[1200];
        snprintf(p, sizeof p, "%s/manifest.tsv", dir);
        CHECK(tu_write_str(p, "index\tname\trows\tfile\n0000\ta\t1\t0000_a.ptn\n")); /* no sha256 column */
    }
    CHECK(!pchie_ternary_folder_open(&tf, dir, &err));
    pchie_ternary_folder_free(&tf);
    pchie_buf_free(&bytes);
    tu_remove_dir(dir);
}

#ifdef _WIN32
static int echo_args_windows(const char *path) {
    int wn = 0;
    LPWSTR *wv = CommandLineToArgvW(GetCommandLineW(), &wn);
    if (!wv) return 1;
    FILE *f = fopen(path, "wb");
    if (!f) { LocalFree(wv); return 1; }
    for (int i = 3; i < wn; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, wv[i], -1, NULL, 0, NULL, NULL);
        char *s = (char *)calloc((size_t)(n > 0 ? n : 1), 1);
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wv[i], -1, s, n, NULL, NULL);
        fprintf(f, "%u:%s\n", (unsigned)(n > 0 ? n - 1 : 0), s);
        free(s);
    }
    LocalFree(wv);
    return fclose(f) == 0 ? 0 : 1;
}
#endif

int main(int argc, char **argv) {
    /* child modes for the spawn test */
    if (argc >= 3 && strcmp(argv[1], "--echo-args") == 0) {
#ifdef _WIN32
        return echo_args_windows(argv[2]);
#else
        FILE *f = fopen(argv[2], "wb");
        if (!f) return 1;
        for (int i = 3; i < argc; ++i) fprintf(f, "%u:%s\n", (unsigned)strlen(argv[i]), argv[i]);
        return fclose(f) == 0 ? 0 : 1;
#endif
    }
    if (argc == 3 && strcmp(argv[1], "--exit") == 0) return atoi(argv[2]);
    test_judge();
    test_q16();
    test_format();
    test_world();
    test_names();
    test_spawn(argc >= 2 ? argv[1] : NULL);
    test_paths();
    test_ternary_folder();
    printf("pchie_hemispheres_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
