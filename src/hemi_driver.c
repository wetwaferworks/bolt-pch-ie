/* Bolt PCHIE (C port) - the hemispheres driver. Port of tools/pchie_hemispheres.cpp; see
 * include/pchie_c/hemi_driver.h. Output, file names, file bytes and Mjolnir arguments are the
 * same as the C++ tool's. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/hemi_driver.h"
#include "pchie/pchie_ternary_convert.h"
#include "pchie_c/hemi_spawn.h"
#include "pchie_c/pc_math.h"
#include "pchie_c/sha256.h"
#include "pchie_c/ternary_folder.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif

#define KA PCHIE_GRID_ACTIONS
#define KGRID PCHIE_HEMI_GRID

void pchie_hemi_options_default(pchie_hemi_options *o) {
    o->cmd = o->gguf = o->ternary = o->data = o->mjolnir = "";
    o->tail_from = 38; o->train_mazes = 6; o->holdout_mazes = 10; o->size = 7; o->classroom_rounds = 2; o->swap_rounds = 2;
    o->threads = 8; o->chunk = 8; o->step_cap = 3;
    o->seed = 1;
    o->save_model = false;
}

static double now_s(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

static double dmax(double a, double b) { return a > b ? a : b; }
static uint64_t u64max(uint64_t a, uint64_t b) { return a > b ? a : b; }

/* ---- the tail weights: ternary and Q4, as BF16 ------------------------------------------ */
typedef struct tail_tensor {
    char hf[160], gguf[96];
    uint64_t rows, cols;
    uint16_t *ternary, *q4, *blend;
    size_t n;
} tail_tensor;

static const char *kSlotsHf[] = {"self_attn.q_proj", "self_attn.o_proj", "mlp.gate_proj", "mlp.up_proj", "mlp.down_proj",
                                 "per_layer_input_gate", "per_layer_projection"};
static const char *kSlotsGguf[] = {"attn_q", "attn_output", "ffn_gate", "ffn_up", "ffn_down", "inp_gate", "proj"};
#define KSLOTS (sizeof kSlotsHf / sizeof kSlotsHf[0])

typedef struct runner {
    pchie_hemi_options o;
    pchie_hemi_backend *b;
    pchie_weight_overlay ov;
    tail_tensor *tail;
    size_t n_tail;
    char manifest_sha[65], gguf_digest[17];
    double trunk_tokens, trunk_s, tail_s;
    uint64_t tails;
    const char *tool;
} runner;

static void tail_free(tail_tensor *t) {
    free(t->ternary);
    free(t->q4);
    free(t->blend);
    memset(t, 0, sizeof *t);
}

/* A ternary tensor, read whole and checked against the manifest's SHA-256 before use. */
static bool load_ternary(const pchie_ternary_folder *folder, const char *name, tail_tensor *t, pchie_err *err) {
    pchie_buf raw;
    pchie_buf_init(&raw);
    if (!pchie_ternary_folder_read_verified(folder, name, 1ull << 31, &raw, err)) return false;
    const char *file = pchie_ternary_folder_find(folder, name)->file;
    ternary_ptn1_view v;
    memset(&v, 0, sizeof v);
    bool ok = false;
    int8_t *codes = NULL;
    if (ternary_parse_ptn1(raw.data, raw.len, raw.len, &v) != TERNARY_CONVERT_OK) { pchie_err_set(err, "%s: not a valid PTN1 file", file); goto done; }
    if (v.rows != t->rows || v.columns != t->cols) { pchie_err_set(err, "%s: shape differs from the model's", file); goto done; }
    if (v.columns % 128 != 0 || v.scale_count != v.rows * (v.columns / 128)) { pchie_err_set(err, "%s: scale count does not match", file); goto done; }
    t->ternary = (uint16_t *)calloc((size_t)(t->rows * t->cols) + 1, sizeof *t->ternary);
    codes = (int8_t *)malloc((size_t)t->cols + 1);
    if (!t->ternary || !codes) { pchie_err_set(err, "out of memory"); goto done; }
    for (uint64_t r = 0; r < t->rows; ++r) {
        if (ternary_unpack_row_i2(v.packed_codes + r * v.bytes_per_row, t->cols, codes) != TERNARY_CONVERT_OK) {
            pchie_err_set(err, "%s: bad row", file);
            goto done;
        }
        for (uint64_t c = 0; c < t->cols; ++c) {
            float scale;
            memcpy(&scale, v.scales_raw + 4 * (r * (t->cols / 128) + c / 128), 4);
            t->ternary[(size_t)(r * t->cols + c)] = pchie_to_bf16((float)codes[(size_t)c] * scale);
        }
    }
    ok = true;
done:
    free(codes);
    pchie_buf_free(&raw);
    return ok;
}

static bool load_q4(FILE *f, const ternary_source_file *src, tail_tensor *t, pchie_err *err) {
    const ternary_source_tensor *st = NULL;
    for (size_t i = 0; i < src->tensor_count; ++i)
        if (src->tensors[i].name && strcmp(t->gguf, src->tensors[i].name) == 0) st = &src->tensors[i]; /* the last match, as in C++ */
    if (!st) { pchie_err_set(err, "GGUF has no %s", t->gguf); return false; }
    if (st->rows != t->rows || st->columns != t->cols) { pchie_err_set(err, "%s: shape differs", t->gguf); return false; }
    t->q4 = (uint16_t *)calloc((size_t)(t->rows * t->cols) + 1, sizeof *t->q4);
    float *rowbuf = (float *)malloc(sizeof(float) * (size_t)t->cols * 64 + 1);
    if (!t->q4 || !rowbuf) { free(rowbuf); pchie_err_set(err, "out of memory"); return false; }
    uint8_t *raw = NULL;
    size_t cap = 0;
    char e[256] = {0};
    for (uint64_t r = 0; r < t->rows; r += 64) {
        const uint64_t n = t->rows - r < 64 ? t->rows - r : 64;
        if (!ternary_read_rows(f, src, st, r, n, &raw, &cap, rowbuf, e, sizeof e)) {
            free(raw);
            free(rowbuf);
            pchie_err_set(err, "%s: %s", t->gguf, e);
            return false;
        }
        for (uint64_t i = 0; i < n * t->cols; ++i) t->q4[(size_t)(r * t->cols + i)] = pchie_to_bf16(rowbuf[(size_t)i]);
    }
    free(raw);
    free(rowbuf);
    return true;
}

static bool runner_init(runner *R, pchie_err *err) {
    pchie_hemi_backend *b = R->b;
    if (!b->ops->load(b->self, &R->o, err)) return false;
    snprintf(R->gguf_digest, sizeof R->gguf_digest, "%016llx", (unsigned long long)b->ops->gguf_directory_digest(b->self));
    const int NL = b->ops->n_layer(b->self), NKV = b->ops->n_layer_kv(b->self);
    if (R->o.tail_from < NKV || R->o.tail_from >= NL) {
        pchie_err_set(err, "--tail-from must name a layer that shares its KV (%d .. %d)", NKV, NL - 1);
        return false;
    }
    if (!b->ops->attach(b->self, R->o.tail_from, err)) return false;
    if (b->ops->gpu_layers(b->self) > R->o.tail_from) { pchie_err_set(err, "the GPU took layers past --tail-from"); return false; }
    R->ov = b->ops->overlay(b->self);
    double tok = 0;
    const double t0 = now_s();
    if (!b->ops->prefix(b->self, &tok, err)) return false;
    R->trunk_s += now_s() - t0;
    R->trunk_tokens += tok;
    return true;
}

static bool load_tail(runner *R, pchie_err *err) {
    pchie_ternary_folder folder;
    pchie_ternary_folder_init(&folder);
    if (!pchie_ternary_folder_open(&folder, R->o.ternary, err)) { pchie_ternary_folder_free(&folder); return false; }
    memcpy(R->manifest_sha, folder.manifest_sha256, 65);
    ternary_source_file src;
    memset(&src, 0, sizeof src);
    char e[256] = {0};
    if (!ternary_open_gguf(R->o.gguf, &src, e, sizeof e)) { pchie_ternary_folder_free(&folder); pchie_err_set(err, "GGUF: %s", e); return false; }
    FILE *f = fopen(R->o.gguf, "rb");
    if (!f) { ternary_source_file_clear(&src); pchie_ternary_folder_free(&folder); pchie_err_set(err, "cannot open the GGUF"); return false; }
    bool ok = true;
    const int NL = R->b->ops->n_layer(R->b->self);
    for (int l = R->o.tail_from; ok && l < NL; ++l) {
        for (size_t s = 0; ok && s < KSLOTS; ++s) {
            tail_tensor t;
            memset(&t, 0, sizeof t);
            snprintf(t.hf, sizeof t.hf, "model.language_model.layers.%d.%s.weight", l, kSlotsHf[s]);
            snprintf(t.gguf, sizeof t.gguf, "blk.%d.%s.weight", l, kSlotsGguf[s]);
            if (!R->ov.ops->shape(R->ov.self, t.hf, &t.rows, &t.cols)) { ok = false; pchie_err_set(err, "model has no %s", t.hf); break; }
            if (!R->ov.ops->editable(R->ov.self, t.hf)) { ok = false; pchie_err_set(err, "%s is not editable here", t.hf); break; }
            ok = load_ternary(&folder, t.hf, &t, err) && load_q4(f, &src, &t, err);
            if (ok) {
                t.n = (size_t)(t.rows * t.cols);
                t.blend = (uint16_t *)calloc(t.n + 1, sizeof *t.blend);
                tail_tensor *nt = (tail_tensor *)realloc(R->tail, (R->n_tail + 1) * sizeof *nt);
                if (!t.blend || !nt) { ok = false; pchie_err_set(err, "out of memory"); if (nt) R->tail = nt; tail_free(&t); break; }
                R->tail = nt;
                R->tail[R->n_tail++] = t;
            } else {
                tail_free(&t);
            }
        }
    }
    fclose(f);
    ternary_source_file_clear(&src);
    pchie_ternary_folder_free(&folder);
    return ok;
}

/* Point the tail at W(i / 8). sha (optional) gets the SHA-256 of every BF16 byte, in order. */
static bool use_blend(runner *R, int i, uint8_t *sha, pchie_err *err) {
    const float t = (float)i / (float)KGRID;
    pchie_sha256_ctx s;
    pchie_sha256_init(&s);
    for (size_t k0 = 0; k0 < R->n_tail; ++k0) {
        tail_tensor *w = &R->tail[k0];
        if (i == 0) memcpy(w->blend, w->ternary, w->n * 2);
        else if (i == KGRID) memcpy(w->blend, w->q4, w->n * 2);
        else
            for (size_t k = 0; k < w->n; ++k) {
                const float a = (1.0f - t) * pchie_from_bf16(w->ternary[k]);
                const float b = t * pchie_from_bf16(w->q4[k]);
                w->blend[k] = pchie_to_bf16(a + b);
            }
        if (sha) {
            /* the BF16 bytes as they lie in memory (little-endian on every target PCHIE builds for) */
            pchie_sha256_update(&s, w->blend, w->n * 2);
        }
        if (!R->ov.ops->set_bf16(R->ov.self, w->hf, w->blend, err)) return false;
    }
    if (sha) pchie_sha256_final(&s, sha);
    return true;
}

static void *trunk(runner *R, const pchie_maze *g) {
    double tok = 0;
    const double t0 = now_s();
    void *c = R->b->ops->trunk(R->b->self, g, &tok);
    R->trunk_s += now_s() - t0;
    R->trunk_tokens += tok;
    return c;
}

static void tail_logits(runner *R, const void *c, float out[KA]) {
    const double t0 = now_s();
    R->b->ops->tail_logits(R->b->self, c, out);
    R->tail_s += now_s() - t0;
    ++R->tails;
}

/* ---- the world's states and every model's distribution on them ------------------------- */
typedef struct state {
    pchie_maze g;
    uint32_t episode, step, legal;
    int8_t f[PCHIE_GRID_FEATURES];
    uint8_t grade[KA];
} state;

typedef struct state_list {
    state *v;
    size_t n;
} state_list;

static void states_free(state_list *s) {
    for (size_t i = 0; i < s->n; ++i) pchie_maze_free(&s->v[i].g);
    free(s->v);
    s->v = NULL;
    s->n = 0;
}

static bool make_states(uint64_t seed, int mazes, int size, state_list *out) {
    out->v = NULL;
    out->n = 0;
    size_t cap = 0;
    uint64_t s = seed;
    int made = 0;
    for (int tries = 0; made < mazes && tries < mazes * 20; ++tries) {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        pchie_maze g;
        pchie_maze_init(&g);
        if (!pchie_maze_generate(&g, s, size, size)) return false;
        pchie_maze_list path;
        if (!pchie_grid_guided_states(&g, &path)) { pchie_maze_free(&g); return false; }
        pchie_maze_free(&g);
        if (path.n < 3) { pchie_maze_list_free(&path); continue; }
        for (size_t k = 0; k < path.n; ++k) {
            if (out->n == cap) {
                cap = cap ? cap * 2 : 64;
                state *nv = (state *)realloc(out->v, cap * sizeof *nv);
                if (!nv) { pchie_maze_list_free(&path); return false; }
                out->v = nv;
            }
            state *st = &out->v[out->n++];
            memset(st, 0, sizeof *st);
            st->g = path.v[k]; /* take ownership of the cells */
            path.v[k].cells = NULL;
            st->episode = (uint32_t)made;
            st->step = (uint32_t)k;
            st->legal = pchie_grid_legal_mask(&st->g);
            pchie_grid_features(&st->g, st->f);
            for (uint32_t a = 0; a < KA; ++a) st->grade[a] = (uint8_t)pchie_grid_grade(&st->g, a);
        }
        pchie_maze_list_free(&path);
        ++made;
    }
    return true;
}

typedef uint16_t dist16[PCHIE_HEMI_MAX_ACTIONS];
/* tables[grid point] -> one distribution per state */
typedef struct tables {
    dist16 *t[KGRID + 1];
    size_t n;
} tables;

static void tables_free(tables *T) {
    for (int i = 0; i <= KGRID; ++i) { free(T->t[i]); T->t[i] = NULL; }
    T->n = 0;
}

static bool fill_tables(runner *R, const state_list *states, tables *out, uint8_t (*shas)[32], bool *have_sha, pchie_err *err) {
    tables_free(out);
    out->n = states->n;
    for (int i = 0; i <= KGRID; ++i) {
        out->t[i] = (dist16 *)calloc(states->n + 1, sizeof(dist16));
        if (!out->t[i]) { pchie_err_set(err, "out of memory"); return false; }
    }
    const bool want_sha = !*have_sha;
    if (want_sha) {
        memset(shas, 0, sizeof(uint8_t[32]) * (KGRID + 1));
        *have_sha = true;
    }
    const size_t chunk = (size_t)R->o.chunk;
    void **cap = (void **)calloc(chunk, sizeof *cap);
    if (!cap) { pchie_err_set(err, "out of memory"); return false; }
    for (size_t c0 = 0; c0 < states->n; c0 += chunk) {
        const size_t c1 = states->n < c0 + chunk ? states->n : c0 + chunk;
        R->ov.ops->restore_all(R->ov.self);
        for (size_t k = c0; k < c1; ++k) cap[k - c0] = trunk(R, &states->v[k].g);
        for (int i = 0; i <= KGRID; ++i) {
            if (!use_blend(R, i, want_sha && c0 == 0 ? shas[i] : NULL, err)) {
                for (size_t k = c0; k < c1; ++k) R->b->ops->release(R->b->self, cap[k - c0]);
                free(cap);
                return false;
            }
            for (size_t k = c0; k < c1; ++k) {
                float lg[KA];
                tail_logits(R, cap[k - c0], lg);
                if (!pchie_hemi_to_q16(lg, KA, states->v[k].legal, out->t[i][k])) {
                    pchie_err_set(err, "a logit was not finite");
                    for (size_t q = c0; q < c1; ++q) R->b->ops->release(R->b->self, cap[q - c0]);
                    free(cap);
                    return false;
                }
            }
        }
        for (size_t k = c0; k < c1; ++k) R->b->ops->release(R->b->self, cap[k - c0]);
        printf("  states %zu/%zu  (trunk %.1f tok/s, tail %.0f ms each)\n", c1, states->n, R->trunk_tokens / dmax(1e-9, R->trunk_s),
               1000.0 * R->tail_s / (double)u64max(1, R->tails));
        fflush(stdout);
    }
    free(cap);
    R->ov.ops->restore_all(R->ov.self);
    return true;
}

static uint32_t play_bp(const state_list *st, const dist16 *t) {
    uint64_t ok = 0;
    for (size_t k = 0; k < st->n; ++k) {
        const uint32_t a = pchie_hemi_pick(t[k], KA, st->v[k].legal);
        ok += a < KA && st->v[k].grade[a] == PCHIE_GRADE_CLEARED;
    }
    return st->n == 0 ? 0 : (uint32_t)(ok * 10000 / st->n);
}

static void make_set(const state_list *st, const dist16 *actor, const dist16 *watcher, uint32_t round, uint8_t pass, uint8_t side,
                     uint64_t seed, const uint8_t *a_sha, const uint8_t *w_sha, uint8_t purpose, pchie_hemi_set *s) {
    pchie_hemi_header h;
    pchie_hemi_header_default(&h);
    h.round = round; h.pass = pass; h.purpose = purpose; h.actor_side = side; h.world = PCHIE_WORLD_GRID_MAZE;
    h.n_features = PCHIE_GRID_FEATURES; h.n_actions = KA; h.seed = seed;
    memcpy(h.actor, a_sha, PCHIE_HEMI_FINGERPRINT);
    memcpy(h.observer, w_sha, PCHIE_HEMI_FINGERPRINT);
    pchie_hemi_set_init(s, &h);
    pchie_err err;
    for (size_t k = 0; k < st->n; ++k) {
        pchie_hemi_record r;
        pchie_hemi_record_default(&r);
        r.episode = st->v[k].episode;
        r.step = (uint16_t)st->v[k].step;
        const uint32_t a = pchie_hemi_pick(actor[k], KA, st->v[k].legal);
        r.actor_move = (uint8_t)(a < KA ? a : 0);
        r.grade = st->v[k].grade[r.actor_move];
        r.verdict = pchie_hemi_judge(watcher[k], KA, st->v[k].legal, r.actor_move);
        memcpy(r.features, st->v[k].f, PCHIE_GRID_FEATURES);
        memcpy(r.actor_probs, actor[k], sizeof r.actor_probs);
        memcpy(r.watcher_probs, watcher[k], sizeof r.watcher_probs);
        if (!pchie_hemi_set_add(s, &r, &err)) { fprintf(stderr, "internal: %s\n", err.msg); exit(1); }
    }
}

typedef struct target {
    size_t state;
    uint32_t move;
    double weight;
} target;
typedef struct target_list {
    target *v;
    size_t n, cap;
} target_list;

static void tl_push(target_list *l, size_t state, uint32_t move, double w) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        target *nv = (target *)realloc(l->v, l->cap * sizeof *nv);
        if (!nv) { fprintf(stderr, "internal: out of memory\n"); exit(1); }
        l->v = nv;
    }
    l->v[l->n].state = state;
    l->v[l->n].move = move;
    l->v[l->n].weight = w;
    ++l->n;
}

/* Mjolnir's combiner: the key decides the sign; a watcher's move counts only where the key
 * failed the actor, the watcher objected with confidence, and as far as it earned trust. */
static void actor_targets(const pchie_hemi_set *s, target_list *out, size_t base) {
    const pchie_hemi_tally t = pchie_hemi_set_tally(s);
    const uint32_t judged = pchie_hemi_tally_judged(&t);
    double trust = judged ? 2.0 * (double)pchie_hemi_tally_judged_right(&t) / (double)judged - 1.0 : 0.0;
    if (trust < 0) trust = 0;
    for (size_t k = 0; k < s->n; ++k) {
        const pchie_hemi_record *r = &s->r[k];
        if (r->grade == PCHIE_GRADE_CLEARED) tl_push(out, base + k, r->actor_move, 1.0);
        else if (r->grade == PCHIE_GRADE_NOT_YET) {
            tl_push(out, base + k, r->actor_move, -0.5);
            if (r->verdict.reason == PCHIE_REASON_PREFER_OTHER && r->verdict.choice != r->actor_move)
                tl_push(out, base + k, r->verdict.choice, 0.75 * trust * r->verdict.confidence_bp / 10000.0);
        }
    }
}

/* Mjolnir's watcher lessons (mj_classroom_watcher_targets). */
static void watcher_targets(const pchie_hemi_set *s, target_list *out) {
    for (size_t k = 0; k < s->n; ++k) {
        const pchie_hemi_record *r = &s->r[k];
        const bool cleared = r->grade == PCHIE_GRADE_CLEARED, failed = r->grade == PCHIE_GRADE_NOT_YET;
        const bool agreed = r->verdict.reason == PCHIE_REASON_AGREE;
        const bool objected = r->verdict.reason == PCHIE_REASON_PREFER_OTHER || r->verdict.reason == PCHIE_REASON_ILLEGAL;
        double w = 0;
        if (objected && cleared) w = 1.0;
        else if (agreed && failed) w = -1.0;
        else if (agreed && cleared) w = 0.25;
        else if (objected && failed) w = -0.25;
        if (w != 0) tl_push(out, k, r->actor_move, w);
    }
}

/* How well a table fits a set of targets: weighted mean log-probability. */
static double fit(const target_list *tg, const dist16 *t) {
    double sum = 0, wsum = 0;
    for (size_t i = 0; i < tg->n; ++i) {
        const target *x = &tg->v[i];
        const double q = (double)t[x->state][x->move];
        const double p = (q > 1.0 ? q : 1.0) / (double)PCHIE_HEMI_PROB_ONE;
        sum += x->weight * pc_log(p);
        wsum += fabs(x->weight);
    }
    return wsum > 0 ? sum / wsum : 0;
}

static int best_point(const target_list *tg, const tables *T, int from, int lo, int hi) {
    int best = -1;
    double best_fit = -1e300;
    for (int i = lo; i <= hi; ++i) {
        if (i == from) continue;
        const double f = fit(tg, T->t[i]);
        if (f > best_fit) { best_fit = f; best = i; }
    }
    return best;
}

/* Mjolnir's gate, started without a shell (see hemi_spawn.h). 0 keep, 3 roll back, anything else refused. */
static int ask_mjolnir(const pchie_hemi_options *o, const char *const *args, size_t n) {
    const char **av = (const char **)calloc(n + 4, sizeof *av);
    if (!av) return 127;
    av[0] = o->mjolnir;
    av[1] = "gate";
    av[2] = "--data";
    av[3] = o->data;
    for (size_t i = 0; i < n; ++i) av[4 + i] = args[i];
    const int rc = pchie_run_program(av, n + 4);
    free(av);
    return rc;
}

static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir1(const char *p) {
#ifdef _WIN32
    return _mkdir(p);
#else
    return mkdir(p, 0777);
#endif
}

/* std::filesystem::create_directories, then is_directory. */
static bool make_dir(const char *d, pchie_err *err) {
    const size_t n = strlen(d);
    char *p = (char *)malloc(n + 1);
    if (!p) { pchie_err_set(err, "cannot make the folder %s", d); return false; }
    memcpy(p, d, n + 1);
    for (size_t i = 1; i <= n; ++i) {
        if (i == n || p[i] == '/' || p[i] == '\\') {
            const char keep = p[i];
            p[i] = 0;
#ifdef _WIN32
            const bool drive = i == 2 && p[1] == ':';
#else
            const bool drive = false;
#endif
            if (!drive && p[0] && !is_dir(p)) mkdir1(p);
            p[i] = keep;
        }
    }
    free(p);
    if (!is_dir(d)) { pchie_err_set(err, "cannot make the folder %s", d); return false; }
    return true;
}

static void point_name(int i, char out[16]) { snprintf(out, 16, "t=%d/8", i); }

static bool save_set(const pchie_hemi_options *o, const char *name, const pchie_hemi_set *s, pchie_buf *path, pchie_err *err) {
    path->len = 0;
    if (!pchie_buf_printf(path, "%s/%s", o->data, name)) { pchie_err_set(err, "out of memory"); return false; }
    uint8_t sha[32];
    return pchie_hemi_set_save(s, pchie_buf_cstr(path), sha, err);
}

static bool write_text(const char *path, const char *text, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = fwrite(text, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static bool save_model(runner *R, int i, const char *dir, pchie_err *err) {
    uint8_t all[32];
    if (!use_blend(R, i, all, err)) return false;
    pchie_buf bin, binnew, man, m, path;
    pchie_buf_init(&bin); pchie_buf_init(&binnew); pchie_buf_init(&man); pchie_buf_init(&m); pchie_buf_init(&path);
    pchie_buf_printf(&bin, "%s/tail.bf16", dir);
    pchie_buf_printf(&binnew, "%s/tail.bf16.new", dir);
    pchie_buf_printf(&man, "%s/manifest.tsv", dir);
    bool result = false;
    FILE *f = fopen(pchie_buf_cstr(&binnew), "wb");
    if (!f) { pchie_err_set(err, "cannot write %s", pchie_buf_cstr(&bin)); goto out; }
    pchie_buf_append_str(&m, "name\trows\tcols\toffset\tbytes\tsha256\n");
    uint64_t off = 0;
    bool ok = true;
    for (size_t k = 0; k < R->n_tail; ++k) {
        const tail_tensor *t = &R->tail[k];
        const size_t n = t->n * 2;
        uint8_t sha[32];
        char hs[65];
        pchie_sha256(t->blend, n, sha);
        pchie_hex(sha, 32, hs);
        ok = ok && fwrite(t->blend, 1, n, f) == n;
        pchie_buf_printf(&m, "%s\t%llu\t%llu\t%llu\t%zu\t%s\n", t->hf, (unsigned long long)t->rows, (unsigned long long)t->cols,
                         (unsigned long long)off, n, hs);
        off += n;
    }
    ok = (fclose(f) == 0) && ok;
    R->ov.ops->restore_all(R->ov.self);
    if (!ok || rename(pchie_buf_cstr(&binnew), pchie_buf_cstr(&bin)) != 0) { pchie_err_set(err, "cannot write %s", pchie_buf_cstr(&bin)); goto out; }
    {
        const bool mf = write_text(pchie_buf_cstr(&man), (const char *)m.data, m.len);
        char pn[16], hall[65];
        point_name(i, pn);
        pchie_hex(all, 32, hall);
        pchie_buf rc;
        pchie_buf_init(&rc);
        pchie_buf_printf(&rc,
                         "The new model: the GGUF below with layers %d..%d replaced by tail.bf16.\n"
                         "gguf\t%s\ngguf_directory_digest\t%s\nternary_manifest_sha256\t%s\nblend\t%s (W = (1 - t) * ternary + t * Q4)\n"
                         "tail_sha256\t%s\n",
                         R->o.tail_from, R->b->ops->n_layer(R->b->self) - 1, R->o.gguf, R->gguf_digest, R->manifest_sha, pn, hall);
        pchie_buf_printf(&path, "%s/RECIPE.txt", dir);
        const bool rf = write_text(pchie_buf_cstr(&path), (const char *)rc.data, rc.len);
        pchie_buf_free(&rc);
        result = mf && rf;
    }
out:
    pchie_buf_free(&bin); pchie_buf_free(&binnew); pchie_buf_free(&man); pchie_buf_free(&m); pchie_buf_free(&path);
    return result;
}

static int cmd_probe(runner *R) {
    pchie_err err;
    err.msg[0] = 0;
    const char *tool = R->tool;
    const int NL = R->b->ops->n_layer(R->b->self), GL = R->b->ops->gpu_layers(R->b->self);
    if (!load_tail(R, &err)) { fprintf(stderr, "%s: %s\n", tool, err.msg); return 1; }
    printf("GPU layers 0..%d, CPU layers %d..%d; tail = layers %d..%d (%zu tensors)\n", GL - 1, GL, NL - 1, R->o.tail_from, NL - 1, R->n_tail);
    for (size_t i = 0; i < R->n_tail; ++i) {
        const tail_tensor *t = &R->tail[i];
        double ab = 0, aa = 0, bb = 0;
        for (size_t k = 0; k < t->n; ++k) {
            const double a = pchie_from_bf16(t->ternary[k]), b = pchie_from_bf16(t->q4[k]);
            ab += a * b; aa += a * a; bb += b * b;
        }
        printf("  %-55s %6llu x %-6llu cosine(ternary, Q4) %.4f\n", t->hf, (unsigned long long)t->rows, (unsigned long long)t->cols,
               ab / sqrt(aa * bb));
    }
    state_list st;
    if (!make_states(R->o.seed, 2, R->o.size, &st)) { fprintf(stderr, "%s: out of memory\n", tool); return 1; }
    {
        pchie_buf d;
        pchie_buf_init(&d);
        if (st.n) pchie_grid_describe(&st.v[0].g, &d);
        printf("%zu states from 2 mazes; first: %s\n", st.n, st.n == 0 ? "-" : pchie_buf_cstr(&d));
        pchie_buf_free(&d);
    }
    uint32_t same = 0, n = 0;
    for (size_t k = 0; k < st.n && k < 4; ++k) {
        void *c = trunk(R, &st.v[k].g);
        float lg[KA], tl[KA];
        tail_logits(R, c, lg); /* the loaded Q4 weights: must equal the full pass */
        const float *full = R->b->ops->full_logits(c);
        for (uint32_t a = 0; a < KA; ++a) { same += memcmp(&lg[a], &full[a], 4) == 0; ++n; }
        if (!use_blend(R, 0, NULL, &err)) { fprintf(stderr, "%s\n", err.msg); return 1; }
        tail_logits(R, c, tl);
        R->ov.ops->restore_all(R->ov.self);
        printf("  state %zu: Q4 logits", k);
        for (uint32_t a = 0; a < KA; ++a) printf(" %s %.3f", pchie_grid_action_name(a), lg[a]);
        printf("\n           ternary tail");
        for (uint32_t a = 0; a < KA; ++a) printf(" %s %.3f", pchie_grid_action_name(a), tl[a]);
        printf("\n");
        R->b->ops->release(R->b->self, c);
    }
    printf("tail against the full forward pass: %u of %u logits identical to the bit\n", same, n);
    printf("trunk %.2f tok/s (%.0f tokens), tail %.0f ms each\n", R->trunk_tokens / R->trunk_s, R->trunk_tokens,
           1000.0 * R->tail_s / (double)u64max(1, R->tails));
    states_free(&st);
    return same == n ? 0 : 1;
}

#define FAIL_RUN(...) do { fprintf(stderr, __VA_ARGS__); rc = 1; goto done; } while (0)

static bool holdout(runner *R, const state_list *hold, const tables *TH, uint8_t (*sha)[32], uint64_t hold_seed, int a, int w,
                    pchie_buf *path, pchie_err *err) {
    pchie_hemi_set s;
    make_set(hold, TH->t[a], TH->t[w], 0, 1, PCHIE_SIDE_LEFT, hold_seed, sha[a], sha[w], PCHIE_PURPOSE_HOLDOUT, &s);
    char name[96];
    if (a == w) snprintf(name, sizeof name, "holdout-%d.mjhemi", a);
    else snprintf(name, sizeof name, "holdout-%d-watched-by-%d.mjhemi", a, w);
    const bool ok = save_set(&R->o, name, &s, path, err);
    pchie_hemi_set_free(&s);
    return ok;
}

static int cmd_run(runner *R) {
    const pchie_hemi_options *o = &R->o;
    const char *tool = R->tool;
    pchie_err err;
    err.msg[0] = 0;
    int rc = 0;
    state_list train = {NULL, 0}, hold = {NULL, 0};
    tables TT, TH;
    memset(&TT, 0, sizeof TT);
    memset(&TH, 0, sizeof TH);
    uint8_t sha[KGRID + 1][32];
    bool have_sha = false;
    /* every path buffer used for Mjolnir's arguments */
    pchie_buf lp, hL, hLa, hRt, hRw, jRt, jRw, f1, f2, hl, hr, hc;
    pchie_buf *bufs[] = {&lp, &hL, &hLa, &hRt, &hRw, &jRt, &jRw, &f1, &f2, &hl, &hr, &hc};
    for (size_t i = 0; i < sizeof bufs / sizeof bufs[0]; ++i) pchie_buf_init(bufs[i]);
    if (!load_tail(R, &err)) FAIL_RUN("%s: %s\n", tool, err.msg);
    if (!make_dir(o->data, &err)) FAIL_RUN("%s: %s\n", tool, err.msg);
    if (!make_states(o->seed * 1000003ull + 11, o->train_mazes, o->size, &train) ||
        !make_states(o->seed * 1000003ull + 977, o->holdout_mazes, o->size, &hold))
        FAIL_RUN("%s: out of memory\n", tool);
    printf("%zu lesson states (%d mazes), %zu holdout states (%d mazes), %dx%d\n", train.n, o->train_mazes, hold.n, o->holdout_mazes,
           o->size, o->size);
    const double t0 = now_s();
    printf("lesson states, 9 points on the line from ternary (t=0) to Q4 (t=8/8):\n");
    if (!fill_tables(R, &train, &TT, sha, &have_sha, &err)) FAIL_RUN("%s\n", err.msg);
    printf("holdout states:\n");
    if (!fill_tables(R, &hold, &TH, sha, &have_sha, &err)) FAIL_RUN("%s\n", err.msg);
    printf("model work: %.0f s\n", now_s() - t0);
    printf("holdout play score along the line:");
    char pn[16], pn2[16];
    for (int i = 0; i <= KGRID; ++i) { point_name(i, pn); printf(" %s:%u", pn, play_bp(&hold, TH.t[i])); }
    printf("\n");

    int L = 0, Rt = KGRID; /* the left starts ternary, the right Q4 */
    char shx[KGRID + 1][65];
    for (int i = 0; i <= KGRID; ++i) pchie_hex(sha[i], 32, shx[i]);
    const uint64_t hold_seed = o->seed * 1000003ull + 977;

    /* ---- stage 1: the classroom */
    printf("== stage 1: the classroom (left acts, right watches)\n");
    for (int r = 1; r <= o->classroom_rounds; ++r) {
        pchie_hemi_set lesson;
        make_set(&train, TT.t[L], TT.t[Rt], (uint32_t)r, 1, PCHIE_SIDE_LEFT, o->seed, sha[L], sha[Rt], PCHIE_PURPOSE_LESSON, &lesson);
        char name[96];
        snprintf(name, sizeof name, "classroom-%d-lesson.mjhemi", r);
        if (!save_set(o, name, &lesson, &lp, &err)) { pchie_hemi_set_free(&lesson); FAIL_RUN("%s\n", err.msg); }
        const pchie_hemi_tally ty = pchie_hemi_set_tally(&lesson);
        target_list at = {NULL, 0, 0}, wt = {NULL, 0, 0};
        actor_targets(&lesson, &at, 0);
        watcher_targets(&lesson, &wt);
        pchie_hemi_set_free(&lesson);
        const int La = best_point(&at, &TT, L, L - o->step_cap > 0 ? L - o->step_cap : 0, L + o->step_cap < KGRID ? L + o->step_cap : KGRID);
        const int Rw = best_point(&wt, &TT, Rt, Rt - o->step_cap > 0 ? Rt - o->step_cap : 0, Rt + o->step_cap < KGRID ? Rt + o->step_cap : KGRID);
        printf("classroom %d: lesson %u steps, cleared %u; watcher agreed-right %u, shared mistakes %u, objected-right %u, "
               "objected-wrong %u, unsure %u; %zu actor targets, %zu watcher targets\n",
               r, ty.steps, ty.cleared, ty.agree_right, ty.agree_wrong, ty.object_right, ty.object_wrong, ty.unsure, at.n, wt.n);
        free(at.v);
        free(wt.v);
        if (!holdout(R, &hold, &TH, sha, hold_seed, L, L, &hL, &err) || !holdout(R, &hold, &TH, sha, hold_seed, La, La, &hLa, &err) ||
            !holdout(R, &hold, &TH, sha, hold_seed, Rt, Rt, &hRt, &err) || !holdout(R, &hold, &TH, sha, hold_seed, Rw, Rw, &hRw, &err) ||
            !holdout(R, &hold, &TH, sha, hold_seed, L, Rt, &jRt, &err) || !holdout(R, &hold, &TH, sha, hold_seed, L, Rw, &jRw, &err))
            FAIL_RUN("%s\n", err.msg);
        point_name(L, pn);
        point_name(La, pn2);
        printf("  actor candidate %s -> %s\n", pn, pn2);
        char rs[16], note[96];
        snprintf(rs, sizeof rs, "%d", r);
        snprintf(note, sizeof note, "left %s to %s", pn, pn2);
        const char *aa[] = {"--kind", "actor", "--round", rs, "--lesson", pchie_buf_cstr(&lp), "--holdout", pchie_buf_cstr(&hL),
                            "--holdout", pchie_buf_cstr(&hLa), "--parent", shx[L], "--candidate", shx[La], "--note", note};
        const int ka = ask_mjolnir(o, aa, sizeof aa / sizeof aa[0]);
        point_name(Rt, pn);
        point_name(Rw, pn2);
        printf("  watcher candidate %s -> %s\n", pn, pn2);
        snprintf(note, sizeof note, "right %s to %s", pn, pn2);
        const char *wa[] = {"--kind", "watcher", "--round", rs, "--lesson", pchie_buf_cstr(&lp), "--holdout", pchie_buf_cstr(&hRt),
                            "--holdout", pchie_buf_cstr(&hRw), "--holdout", pchie_buf_cstr(&jRt), "--holdout", pchie_buf_cstr(&jRw),
                            "--parent", shx[Rt], "--candidate", shx[Rw], "--note", note};
        const int kw = ask_mjolnir(o, wa, sizeof wa / sizeof wa[0]);
        if (ka != 0 && ka != 3) FAIL_RUN("Mjolnir refused the actor decision (%d)\n", ka);
        if (kw != 0 && kw != 3) FAIL_RUN("Mjolnir refused the watcher decision (%d)\n", kw);
        if (ka == 0) L = La;
        if (kw == 0) Rt = Rw;
        if (ka != 0 && kw != 0) { printf("  nothing kept; the classroom stops\n"); break; }
    }
    point_name(L, pn);
    point_name(Rt, pn2);
    printf("after the classroom: left %s (%u bp), right %s (%u bp)\n", pn, play_bp(&hold, TH.t[L]), pn2, play_bp(&hold, TH.t[Rt]));

    /* ---- stage 2: the hemisphere swap */
    printf("== stage 2: the hemisphere swap\n");
    int child_kept = -1;
    for (int r = 1; r <= o->swap_rounds; ++r) {
        pchie_hemi_set p1, p2;
        make_set(&train, TT.t[L], TT.t[Rt], (uint32_t)r, 1, PCHIE_SIDE_LEFT, o->seed, sha[L], sha[Rt], PCHIE_PURPOSE_LESSON, &p1);
        make_set(&train, TT.t[Rt], TT.t[L], (uint32_t)r, 2, PCHIE_SIDE_RIGHT, o->seed, sha[Rt], sha[L], PCHIE_PURPOSE_LESSON, &p2);
        char n1[64], n2[64];
        snprintf(n1, sizeof n1, "swap-%d-pass1.mjhemi", r);
        snprintf(n2, sizeof n2, "swap-%d-pass2.mjhemi", r);
        if (!save_set(o, n1, &p1, &f1, &err) || !save_set(o, n2, &p2, &f2, &err)) {
            pchie_hemi_set_free(&p1);
            pchie_hemi_set_free(&p2);
            FAIL_RUN("%s\n", err.msg);
        }
        target_list tg = {NULL, 0, 0};
        actor_targets(&p1, &tg, 0);
        actor_targets(&p2, &tg, 0); /* the same states in the same order, so the indices line up */
        const int lo = (L < Rt ? L : Rt) + 1, hi = (L > Rt ? L : Rt) - 1;
        const pchie_hemi_tally t1 = pchie_hemi_set_tally(&p1), t2 = pchie_hemi_set_tally(&p2);
        pchie_hemi_set_free(&p1);
        pchie_hemi_set_free(&p2);
        if (lo > hi) { printf("swap %d: the parents are neighbours on the line; no child lies between them\n", r); free(tg.v); break; }
        const int C = best_point(&tg, &TT, -1, lo, hi);
        /* which parent is the stronger one only decides which side the child takes; Mjolnir scores all three */
        const uint32_t sl = play_bp(&hold, TH.t[L]), sr = play_bp(&hold, TH.t[Rt]);
        point_name(C, pn);
        printf("swap %d: pass 1 cleared %u of %u, pass 2 cleared %u of %u; child %s from %zu targets\n", r, t1.cleared, t1.steps, t2.cleared,
               t2.steps, pn, tg.n);
        free(tg.v);
        if (!holdout(R, &hold, &TH, sha, hold_seed, L, L, &hl, &err) || !holdout(R, &hold, &TH, sha, hold_seed, Rt, Rt, &hr, &err) ||
            !holdout(R, &hold, &TH, sha, hold_seed, C, C, &hc, &err))
            FAIL_RUN("%s\n", err.msg);
        char rs[16], note[64];
        snprintf(rs, sizeof rs, "%d", r);
        snprintf(note, sizeof note, "child %s", pn);
        const char *sa[] = {"--kind", "swap", "--round", rs, "--lesson", pchie_buf_cstr(&f1), "--lesson", pchie_buf_cstr(&f2),
                            "--holdout", pchie_buf_cstr(&hl), "--holdout", pchie_buf_cstr(&hr), "--holdout", pchie_buf_cstr(&hc),
                            "--parent", shx[sl >= sr ? L : Rt], "--other", shx[sl >= sr ? Rt : L], "--candidate", shx[C], "--note", note};
        const int k = ask_mjolnir(o, sa, sizeof sa / sizeof sa[0]);
        if (k != 0 && k != 3) FAIL_RUN("Mjolnir refused the swap decision (%d)\n", k);
        if (k == 3) break;
        child_kept = C;
        /* the stronger parent moves to the other side, the child takes its old side */
        if (sl >= sr) { Rt = L; L = C; } else { L = Rt; Rt = C; }
    }
    int final_point = child_kept;
    if (final_point < 0) final_point = play_bp(&hold, TH.t[L]) >= play_bp(&hold, TH.t[Rt]) ? L : Rt;
    point_name(final_point, pn);
    printf("new model: %s, holdout %u bp (%s)\n", pn, play_bp(&hold, TH.t[final_point]),
           child_kept >= 0 ? "a swap child that beat both parents" : "no swap child was kept; the stronger classroom side");
    printf("tail sha256 %s\n", shx[final_point]);
    if (o->save_model) {
        pchie_buf dir;
        pchie_buf_init(&dir);
        pchie_buf_printf(&dir, "%s/new-model", o->data);
        if (!make_dir(pchie_buf_cstr(&dir), &err)) { pchie_buf_free(&dir); FAIL_RUN("%s: %s\n", tool, err.msg); }
        if (!save_model(R, final_point, pchie_buf_cstr(&dir), &err)) { pchie_buf_free(&dir); FAIL_RUN("%s\n", err.msg); }
        printf("saved the new model's tail to %s (tail.bf16, manifest.tsv, RECIPE.txt)\n", pchie_buf_cstr(&dir));
        pchie_buf_free(&dir);
    }
    printf("trunk %.2f tok/s over %.0f tokens; %llu tails at %.0f ms\n", R->trunk_tokens / R->trunk_s, R->trunk_tokens,
           (unsigned long long)R->tails, 1000.0 * R->tail_s / (double)u64max(1, R->tails));
done:
    for (size_t i = 0; i < sizeof bufs / sizeof bufs[0]; ++i) pchie_buf_free(bufs[i]);
    tables_free(&TT);
    tables_free(&TH);
    states_free(&train);
    states_free(&hold);
    return rc;
}

static int usage(const char *tool) {
    fprintf(stderr,
            "usage: %s probe --gguf FILE --ternary DIR [--tail-from 38] [--threads 8]\n"
            "       %s run --gguf FILE --ternary DIR --data DIR --mjolnir MJ_HEMI\n"
            "                [--tail-from 38] [--train-mazes 6] [--holdout-mazes 10] [--size 7] [--seed 1]\n"
            "                [--classroom-rounds 2] [--swap-rounds 2] [--threads 8] [--chunk 8] [--step-cap 3]\n"
            "                [--save-model]\n",
            tool, tool);
    return 2;
}

static bool parse_int(const char *s, int lo, int hi, int *out) {
    char *end = NULL;
    const long v = strtol(s, &end, 10);
    if (!s[0] || *end || v < lo || v > hi) return false;
    *out = (int)v;
    return true;
}

static bool is_regular_file(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

int pchie_hemispheres_main(int argc, char **argv, pchie_hemi_backend *b) {
    const char *tool = b->tool_name ? b->tool_name : "pchie_hemispheres";
    pchie_hemi_options o;
    pchie_hemi_options_default(&o);
    if (argc < 2) return usage(tool);
    o.cmd = argv[1];
    if (strcmp(o.cmd, "probe") != 0 && strcmp(o.cmd, "run") != 0) return usage(tool);
    for (int i = 2; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "--save-model") == 0) { o.save_model = true; continue; }
        if (i + 1 >= argc) return usage(tool);
        const char *v = argv[++i];
        int n = 0;
        if (strcmp(a, "--gguf") == 0) o.gguf = v;
        else if (strcmp(a, "--ternary") == 0) o.ternary = v;
        else if (strcmp(a, "--data") == 0) o.data = v;
        else if (strcmp(a, "--mjolnir") == 0) o.mjolnir = v;
        else if (strcmp(a, "--tail-from") == 0 && parse_int(v, 1, 255, &n)) o.tail_from = n;
        else if (strcmp(a, "--train-mazes") == 0 && parse_int(v, 1, 200, &n)) o.train_mazes = n;
        else if (strcmp(a, "--holdout-mazes") == 0 && parse_int(v, 1, 400, &n)) o.holdout_mazes = n;
        else if (strcmp(a, "--size") == 0 && parse_int(v, 5, 16, &n)) o.size = n;
        else if (strcmp(a, "--seed") == 0 && parse_int(v, 0, 1000000, &n)) o.seed = (uint64_t)n;
        else if (strcmp(a, "--classroom-rounds") == 0 && parse_int(v, 0, 8, &n)) o.classroom_rounds = n;
        else if (strcmp(a, "--swap-rounds") == 0 && parse_int(v, 0, 8, &n)) o.swap_rounds = n;
        else if (strcmp(a, "--threads") == 0 && parse_int(v, 1, 64, &n)) o.threads = n;
        else if (strcmp(a, "--chunk") == 0 && parse_int(v, 1, 64, &n)) o.chunk = n;
        else if (strcmp(a, "--step-cap") == 0 && parse_int(v, 1, KGRID, &n)) o.step_cap = n;
        else return usage(tool);
    }
    const bool run = strcmp(o.cmd, "run") == 0, probe = strcmp(o.cmd, "probe") == 0;
    if (!o.gguf[0] || !o.ternary[0]) return usage(tool);
    if (run && (!o.data[0] || !o.mjolnir[0])) return usage(tool);
    { /* every path is checked before use; none of them ever reaches a shell */
        const char *names[] = {"--gguf", "--ternary", "--data", "--mjolnir"};
        const char *vals[] = {o.gguf, o.ternary, o.data, o.mjolnir};
        for (int k = 0; k < 4; ++k) {
            pchie_err why;
            if (!vals[k][0] && probe) continue;
            if (!pchie_path_ok(vals[k], strlen(vals[k]), &why)) { fprintf(stderr, "%s: %s: %s\n", tool, names[k], why.msg); return 2; }
        }
        if (run && !is_regular_file(o.mjolnir)) {
            fprintf(stderr, "%s: --mjolnir must name the mj_hemi program file\n", tool);
            return 2;
        }
    }
    runner R;
    memset(&R, 0, sizeof R);
    R.o = o;
    R.b = b;
    R.tool = tool;
    pchie_err err;
    err.msg[0] = 0;
    if (!runner_init(&R, &err)) { fprintf(stderr, "%s: %s\n", tool, err.msg); return 1; }
    const int rc = probe ? cmd_probe(&R) : cmd_run(&R);
    for (size_t i = 0; i < R.n_tail; ++i) tail_free(&R.tail[i]);
    free(R.tail);
    return rc;
}
