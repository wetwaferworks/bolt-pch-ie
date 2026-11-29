/* Bolt PCHIE (C port) - the hemisphere-layer parity transcript. Prints, from the C port, the
 * very transcript parity/orig_hemi_dump.cpp prints from the original C++ (mazes, oracle,
 * world, Q16, verdicts, BF16, MJHEMI2 sets and corruptions, names, paths, command lines,
 * ternary manifests). The SHA-256 of the original's transcript is the golden in
 * tests/golden/hemi_dump.sha256. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi.h"
#include "pchie_c/hemi_set.h"
#include "pchie_c/hemi_spawn.h"
#include "pchie_c/hemi_world.h"
#include "pchie_c/sha256.h"
#include "pchie_c/ternary_folder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rs = 0x5EEDull;
static uint64_t nx(void) { rs = pchie_splitmix64(rs); return rs; }
static const char *hx(const uint8_t *p, size_t n, char out[65]) {
    uint8_t d[32];
    pchie_sha256(p, n, d);
    pchie_hex(d, 32, out);
    return out;
}
static const char *mhx(const pchie_maze *g, char out[65]) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_maze_canonical_bytes(g, &b);
    hx(b.data, b.len, out);
    pchie_buf_free(&b);
    return out;
}

int main(void) {
    char h1[65];
    for (int size = 5; size <= 16; ++size)
        for (uint64_t seed = 0; seed < 60; ++seed) {
            pchie_maze g;
            pchie_maze_init(&g);
            pchie_maze_generate(&g, seed * 1000003ull + (uint64_t)size, size, size + ((int)seed % 3));
            printf("maze %d %llu %s len=%d pits=%d", size, (unsigned long long)seed, mhx(&g, h1), pchie_oracle_shortest_length(&g),
                   pchie_oracle_shortest_length_avoiding_pits(&g));
            for (uint32_t t = 4; t <= 9; ++t) printf(" d%u=%d", t, pchie_oracle_dist_to_subgoal(&g, t));
            printf("\n");
            pchie_maze_list path;
            pchie_grid_guided_states(&g, &path);
            pchie_action_list key;
            pchie_oracle_shortest_path(&g, &key);
            printf(" path");
            for (size_t k = 0; k < key.n; ++k) printf(" %d", (int)key.v[k]);
            printf("\n");
            for (size_t k = 0; k < path.n; ++k) {
                int8_t f[8];
                pchie_grid_features(&path.v[k], f);
                printf(" s%zu %s m=%u f=", k, mhx(&path.v[k], h1), pchie_grid_legal_mask(&path.v[k]));
                for (int i = 0; i < 8; ++i) printf("%d,", f[i]);
                printf(" g=");
                for (uint32_t a = 0; a < 7; ++a) printf("%d", (int)pchie_grid_grade(&path.v[k], a));
                pchie_buf d;
                pchie_buf_init(&d);
                pchie_grid_describe(&path.v[k], &d);
                printf(" |%s|\n", pchie_buf_cstr(&d));
                pchie_buf_free(&d);
            }
            pchie_action_list_free(&key);
            pchie_maze_list_free(&path);
            pchie_maze_free(&g);
        }
    {
        pchie_maze b, c, t;
        pchie_maze_init(&b);
        pchie_maze_init(&c);
        pchie_maze_init(&t);
        pchie_maze_pit_safe_bypass(&b);
        printf("bypass %s %d %d\n", mhx(&b, h1), pchie_oracle_shortest_length(&b), pchie_oracle_shortest_length_avoiding_pits(&b));
        pchie_maze_closed_box(&c, 6, 4);
        printf("box %s %d\n", mhx(&c, h1), pchie_oracle_shortest_length(&c));
        pchie_maze_generate(&t, 9, 4, 4);
        printf("tiny %s %d\n", mhx(&t, h1), pchie_oracle_shortest_length(&t));
        pchie_maze_free(&b);
        pchie_maze_free(&c);
        pchie_maze_free(&t);
    }
    for (int i = 0; i < 4000; ++i) {
        const uint32_t n = 2 + (uint32_t)(nx() % 15);
        const uint32_t legal = (uint32_t)nx() & ((1u << n) - 1);
        float lg[16];
        for (uint32_t a = 0; a < 16; ++a) {
            const uint64_t r = nx();
            lg[a] = (float)((int64_t)(r % 200001) - 100000) / (float)(1 + (r >> 40) % 5000);
        }
        uint16_t p[16];
        const bool ok = pchie_hemi_to_q16(lg, n, legal, p);
        printf("q %d", ok);
        for (uint32_t a = 0; a < 16; ++a) printf(" %u", p[a]);
        const uint32_t am = (uint32_t)(nx() % 17);
        const pchie_hemi_verdict v = pchie_hemi_judge(p, n, legal, am);
        printf(" | %u %u %d %d %u pick=%u\n", v.choice, (unsigned)v.reason, v.score_bp, v.confidence_bp, am, pchie_hemi_pick(p, n, legal));
    }
    for (int i = 0; i < 20000; ++i) {
        uint32_t u = (uint32_t)nx();
        float f;
        memcpy(&f, &u, 4);
        const uint16_t b = pchie_to_bf16(f);
        const float g = pchie_from_bf16(b);
        uint32_t gu;
        memcpy(&gu, &g, 4);
        if (i < 50 || i % 97 == 0) printf("bf %08x %04x %08x\n", u, b, gu);
    }
    for (int t = 0; t < 300; ++t) {
        pchie_hemi_header h;
        pchie_hemi_header_default(&h);
        h.round = (uint32_t)nx(); h.pass = (uint8_t)(1 + nx() % 2); h.actor_side = (uint8_t)(nx() % 2);
        h.world = (uint8_t)(1 + nx() % 3); h.n_features = (uint8_t)(1 + nx() % 64); h.n_actions = (uint8_t)(2 + nx() % 15);
        h.purpose = (uint8_t)(1 + nx() % 2); h.seed = nx();
        for (int k = 0; k < 32; ++k) h.actor[k] = (uint8_t)nx();
        for (int k = 0; k < 32; ++k) h.observer[k] = (uint8_t)nx();
        pchie_hemi_set s, back;
        pchie_hemi_set_init(&s, &h);
        pchie_hemi_set_init(&back, NULL);
        pchie_err err;
        const uint32_t nrec = (uint32_t)(nx() % 40);
        uint32_t ep = 0, st = 0;
        for (uint32_t i = 0; i < nrec; ++i) {
            pchie_hemi_record r;
            pchie_hemi_record_default(&r);
            if (nx() % 3 == 0) { ++ep; st = 0; } else ++st;
            r.episode = ep; r.step = (uint16_t)st;
            for (uint32_t f = 0; f < h.n_features; ++f) r.features[f] = (int8_t)nx();
            float lg[16];
            for (int k = 0; k < 16; ++k) lg[k] = (float)((int)(nx() % 2001) - 1000) / 100.0f;
            const uint32_t legal = ((uint32_t)nx() & ((1u << h.n_actions) - 1)) | 1u;
            pchie_hemi_to_q16(lg, h.n_actions, legal, r.actor_probs);
            for (int k = 0; k < 16; ++k) lg[k] = (float)((int)(nx() % 2001) - 1000) / 100.0f;
            pchie_hemi_to_q16(lg, h.n_actions, legal, r.watcher_probs);
            r.actor_move = (uint8_t)pchie_hemi_pick(r.actor_probs, h.n_actions, legal);
            r.verdict = pchie_hemi_judge(r.watcher_probs, h.n_actions, legal, r.actor_move);
            r.grade = (uint8_t)(1 + nx() % 3);
            if (!pchie_hemi_set_add(&s, &r, &err)) printf("add refused: %s\n", err.msg);
        }
        pchie_buf b;
        pchie_buf_init(&b);
        pchie_hemi_set_encode(&s, &b);
        const bool ok = pchie_hemi_set_parse(b.data, b.len, &back, &err);
        const pchie_hemi_tally ty = pchie_hemi_set_tally(&back);
        printf("set %d %zu %s parse=%d %u %u %u %u %u %u %u %u jbp=%u\n", t, b.len, hx(b.data, b.len, h1), ok, ty.steps, ty.cleared,
               ty.not_yet, ty.agree_right, ty.agree_wrong, ty.object_right, ty.object_wrong, ty.unsure, pchie_hemi_tally_judge_bp(&ty));
        uint8_t *c = (uint8_t *)malloc(b.len);
        for (int k = 0; k < 6; ++k) {
            memcpy(c, b.data, b.len);
            const size_t at = (size_t)(nx() % b.len);
            c[at] = (uint8_t)nx();
            if (k % 2) pchie_sha256(c, b.len - 32, c + b.len - 32);
            err.msg[0] = 0;
            const bool pk = pchie_hemi_set_parse(c, b.len - (k == 4 ? 1 : 0), &back, &err);
            printf("  bad %zu %d %s n=%zu\n", at, pk, err.msg, back.n);
        }
        free(c);
        pchie_buf_free(&b);
        pchie_hemi_set_free(&s);
        pchie_hemi_set_free(&back);
    }
    static const char *names[] = {"model.language_model.layers.38.mlp.up_proj.weight", "model.language_model.layers.7.self_attn.k_proj.weight",
                                  "model.language_model.layers.0.self_attn.v_proj.weight", "model.language_model.layers.1234.mlp.down_proj.weight",
                                  "model.language_model.layers.12345.mlp.down_proj.weight", "model.language_model.layers.", "model.language_model.layers.5",
                                  "model.language_model.layers.5.per_layer_input_gate.weight", "model.language_model.layers.5.self_attn.o_proj.weightx",
                                  "model.language_model.layers.00.mlp.gate_proj.weight"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        int l = -1, s = -1;
        const bool ok = pchie_gemma4_parse_name(names[i], strlen(names[i]), &l, &s);
        printf("name %d %d %d\n", ok, l, s);
    }
    for (int i = 0; i < 3000; ++i) {
        char p[1100];
        size_t len = (size_t)(nx() % 12);
        for (size_t k = 0; k < len; ++k) {
            const uint64_t r = nx();
            p[k] = (char)(r % 5 == 0 ? (r >> 8) % 256 : 'a' + (r >> 8) % 26);
        }
        if (i % 50 == 0) { len = 1020 + (size_t)(nx() % 10); memset(p, 'z', len); }
        p[len] = 0;
        pchie_err why;
        why.msg[0] = 0;
        const bool ok = pchie_path_ok(p, len, &why);
        const char *av[3] = {p, "x \"y\\", p};
        const size_t lens[3] = {len, strlen("x \"y\\"), len};
        uint16_t *w = NULL;
        size_t wn = 0;
        const bool wok = pchie_windows_command_line_n(av, lens, 3, &w, &wn);
        printf("path %d [%s] cl=%d", ok, why.msg, wok);
        for (size_t k = 0; wok && k < wn; ++k) printf(" %x", (unsigned)w[k]);
        printf("\n");
        free(w);
    }
    for (int i = 0; i < 2000; ++i) {
        pchie_buf m;
        pchie_buf_init(&m);
        pchie_buf_append_str(&m, (i % 7 == 0) ? "" : (i % 5 == 0 ? "name\tfile\n" : "index\tname\tsha256\tfile\n"));
        const int lines = (int)(nx() % 6);
        for (int k = 0; k < lines; ++k) {
            const uint64_t r = nx();
            char sha[65];
            for (int q = 0; q < 64; ++q) sha[q] = "0123456789abcdef"[nx() % 16];
            sha[64] = 0;
            if (r % 11 == 0) sha[3] = 'G';
            char file[32];
            if (r % 13 == 0) strcpy(file, "../x");
            else if (r % 17 == 0) file[0] = 0;
            else snprintf(file, sizeof file, "f%llu.ptn", (unsigned long long)(r % 100));
            pchie_buf_printf(&m, "%d\t%c\t%s\t%s%s%s", k, (char)('a' + r % 4), sha, file, (r % 19 == 0) ? "\textra" : "",
                             (r % 3 == 0) ? "\r\n" : "\n");
            if (r % 23 == 0) pchie_buf_append(&m, "bad\0line\n", 9);
        }
        pchie_ternary_folder tf;
        pchie_ternary_folder_init(&tf);
        pchie_err err;
        const bool ok = pchie_ternary_folder_parse(&tf, m.data, m.len, &err);
        printf("tsv %d %zu %s [%s]", ok, tf.n, tf.manifest_sha256, ok ? "" : err.msg);
        for (size_t k = 0; k < tf.n; ++k) printf(" %s=%s:%.6s", tf.by_name[k].name, tf.by_name[k].file, tf.by_name[k].sha256);
        printf("\n");
        pchie_ternary_folder_free(&tf);
        pchie_buf_free(&m);
    }
    return 0;
}
