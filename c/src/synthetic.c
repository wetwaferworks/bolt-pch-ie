/* Synthetic CPU model for testing the SAME Classroom/swap driver and sealed evidence path.
 * Deliberately tiny; no claim of Gemma4 accuracy or real-model parity. */
#include "pchie_c/synthetic.h"
#include "pchie_c/sha256.h"
#include "pchie/pchie_ternary_convert.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define NT 14
#define D 256
#define A 6
#define NW (A * D)
static const char *const hf[] = {"self_attn.q_proj", "self_attn.o_proj",     "mlp.gate_proj",       "mlp.up_proj",
                                 "mlp.down_proj",    "per_layer_input_gate", "per_layer_projection"};
static const char *const gg[] = {"attn_q", "attn_output", "ffn_gate", "ffn_up", "ffn_down", "inp_gate", "proj"};
typedef struct synthetic {
    uint16_t base[NT][NW];
    const uint16_t *w[NT];
    int tail_from;
    uint64_t digest;
} synthetic;
typedef struct captured {
    float x[D], full[A];
} captured;
static void names(int k, char *h, char *g) {
    if (h) snprintf(h, 160, "model.language_model.layers.%d.%s.weight", 4 + k / 7, hf[k % 7]);
    if (g) snprintf(g, 96, "blk.%d.%s.weight", 4 + k / 7, gg[k % 7]);
}
static int index_of(const char *name) {
    char h[160];
    for (int k = 0; k < NT; ++k) {
        names(k, h, NULL);
        if (!strcmp(h, name)) return k;
    }
    return -1;
}
static void restore(void *s) {
    synthetic *m = s;
    for (int k = 0; k < NT; ++k)
        m->w[k] = m->base[k];
}
static bool shape(const void *s, const char *name, uint64_t *r, uint64_t *c) {
    (void)s;
    if (index_of(name) < 0) return false;
    *r = A;
    *c = D;
    return true;
}
static bool editable(const void *s, const char *name) {
    const synthetic *m = s;
    int k = index_of(name);
    return k >= 0 && 4 + k / 7 >= m->tail_from;
}
static bool set(void *s, const char *name, const uint16_t *data, pchie_err *err) {
    synthetic *m = s;
    int k = index_of(name);
    if (!editable(s, name)) {
        pchie_err_set(err, "not editable: %s", name);
        return false;
    }
    m->w[k] = data;
    return true;
}
static const pchie_weight_overlay_ops ov_ops = {shape, editable, set, restore};
static pchie_weight_overlay overlay(void *s) {
    pchie_weight_overlay v = {&ov_ops, s};
    return v;
}
static bool load(void *s, const pchie_hemi_options *o, pchie_err *err) {
    synthetic *m = s;
    ternary_source_file src = {0};
    char e[256] = {0};
    if (!ternary_open_gguf(o->gguf, &src, e, sizeof e)) {
        pchie_err_set(err, "GGUF: %s", e);
        return false;
    }
    FILE *f = fopen(o->gguf, "rb");
    bool ok = f != NULL;
    uint8_t *raw = NULL;
    size_t cap = 0;
    float row[NW];
    pchie_sha256_ctx sha;
    pchie_sha256_init(&sha);
    for (int k = 0; ok && k < NT; ++k) {
        char g[96];
        names(k, NULL, g);
        const ternary_source_tensor *t = NULL;
        for (size_t j = 0; j < src.tensor_count; ++j)
            if (!strcmp(src.tensors[j].name, g)) t = &src.tensors[j];
        if (!t || t->rows != A || t->columns != D) {
            snprintf(e, sizeof e, "synthetic fixture missing or wrong shape: %s", g);
            ok = false;
            break;
        }
        if (!ternary_read_rows(f, &src, t, 0, A, &raw, &cap, row, e, sizeof e)) {
            ok = false;
            break;
        }
        for (int j = 0; j < NW; ++j)
            m->base[k][j] = pchie_to_bf16(row[j]);
        pchie_sha256_update(&sha, g, strlen(g));
        pchie_sha256_update(&sha, m->base[k], sizeof m->base[k]);
    }
    uint8_t digest[32];
    pchie_sha256_final(&sha, digest);
    m->digest = 0;
    for (int i = 0; i < 8; ++i)
        m->digest |= (uint64_t)digest[i] << (8 * i);
    free(raw);
    if (f) fclose(f);
    ternary_source_file_clear(&src);
    restore(m);
    if (!ok) pchie_err_set(err, "%s", e[0] ? e : "cannot open the GGUF");
    return ok;
}
static int layers(const void *s) {
    (void)s;
    return 6;
}
static int kv(const void *s) {
    (void)s;
    return 3;
}
static int gpu(const void *s) {
    (void)s;
    return 0;
}
static uint64_t digest(const void *s) {
    return ((const synthetic *)s)->digest;
}
static bool attach(void *s, int n, pchie_err *err) {
    if (n != 4) {
        pchie_err_set(err, "synthetic backend requires --tail-from 4");
        return false;
    }
    ((synthetic *)s)->tail_from = n;
    return true;
}
static bool prefix(void *s, double *tok, pchie_err *e) {
    (void)s;
    (void)e;
    *tok += 1;
    return true;
}
static void tail(void *s, const void *c, float out[A]) {
    synthetic *m = s;
    const captured *cap = c;
    float x[D];
    memcpy(x, cap->x, sizeof x);
    for (int k = 0; k < NT; ++k) {
        float y[A] = {0};
        for (int r = 0; r < A; ++r) {
            float sum = 0;
            for (int j = 0; j < D; ++j)
                sum += pchie_from_bf16(m->w[k][r * D + j]) * x[j];
            y[r] = tanhf(sum * 0.125f);
        }
        for (int j = 0; j < D; ++j)
            x[j] += y[j % A] * 0.0625f;
    }
    for (int a = 0; a < A; ++a) {
        float z = 0;
        for (int j = a; j < D; j += A)
            z += x[j];
        out[a] = 4.0f * tanhf(z * 0.0625f);
    }
}
static void *trunk(void *s, const pchie_maze *g, double *tok) {
    captured *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    pchie_buf text;
    pchie_buf_init(&text);
    pchie_grid_describe(g, &text);
    uint8_t h[32];
    pchie_sha256(text.data, text.len, h);
    for (int j = 0; j < D; ++j)
        c->x[j] = ((int)h[j % 32] - 128) * (1.0f / 128.0f) + (float)(j % 7) * 0.03125f;
    *tok += (double)text.len;
    pchie_buf_free(&text);
    tail(s, c, c->full);
    return c;
}
static const float *full(const void *c) {
    return ((const captured *)c)->full;
}
static void release(void *s, void *c) {
    (void)s;
    free(c);
}
static void destroy(void *s) {
    free(s);
}
static const pchie_hemi_backend_ops ops = {load,    layers, kv,   attach, prefix,  gpu,    digest,
                                           overlay, trunk,  tail, full,   release, destroy};
bool pchie_synthetic_backend(pchie_hemi_backend *b, pchie_err *err) {
    memset(b, 0, sizeof *b);
    b->self = calloc(1, sizeof(synthetic));
    if (!b->self) {
        pchie_err_set(err, "out of memory");
        return false;
    }
    b->ops = &ops;
    b->tool_name = "pchie_hemispheres";
    return true;
}

static void le32(FILE *f, uint32_t x) {
    for (int j = 0; j < 4; ++j)
        fputc((int)(x >> (8 * j)) & 255, f);
}
static void le64(FILE *f, uint64_t x) {
    for (int j = 0; j < 8; ++j)
        fputc((int)(x >> (8 * j)) & 255, f);
}
static void str(FILE *f, const char *s) {
    le64(f, strlen(s));
    fwrite(s, 1, strlen(s), f);
}
static uint64_t next(uint64_t *s) {
    *s = *s * 6364136223846793005ull + 1442695040888963407ull;
    return *s;
}
bool pchie_synthetic_fixture(const char *dir, pchie_err *err) {
    char path[4096];
    snprintf(path, sizeof path, "%s/model.gguf", dir);
    FILE *f = fopen(path, "wb");
    if (!f) {
        pchie_err_set(err, "cannot create fixture %s", path);
        return false;
    }
    fwrite("GGUF", 1, 4, f);
    le32(f, 3);
    le64(f, NT);
    le64(f, 0);
    for (int k = 0; k < NT; ++k) {
        char g[96];
        names(k, NULL, g);
        str(f, g);
        le32(f, 2);
        le64(f, D);
        le64(f, A);
        le32(f, 12);
        le64(f, (uint64_t)k * A * 144);
    }
    while (ftell(f) % 32)
        fputc(0, f);
    uint64_t rng = 42;
    for (int k = 0; k < NT; ++k)
        for (int r = 0; r < A; ++r) {
            uint8_t block[144];
            block[0] = 0;
            block[1] = 0x1c;
            block[2] = 0;
            block[3] = 0x1c;
            for (int j = 4; j < 144; ++j)
                block[j] = (uint8_t)(next(&rng) >> 56);
            fwrite(block, 1, sizeof block, f);
        }
    bool ok = !ferror(f);
    ok = (fclose(f) == 0) && ok;
    snprintf(path, sizeof path, "%s/manifest.tsv", dir);
    f = fopen(path, "wb");
    if (!f) {
        pchie_err_set(err, "cannot create fixture manifest");
        return false;
    }
    fputs("name\tsha256\tfile\n", f);
    for (int k = 0; ok && k < NT; ++k) {
        uint8_t packed[A * D / 4];
        float scales[A * D / 128];
        int8_t codes[D];
        for (int r = 0; r < A; ++r) {
            for (int j = 0; j < D; ++j)
                codes[j] = (int8_t)((next(&rng) >> 32) % 3) - 1;
            ternary_pack_row_i2(codes, D, packed + r * D / 4);
        }
        for (int j = 0; j < A * D / 128; ++j)
            scales[j] = (float)(1 + ((next(&rng) >> 32) % 8)) * 0.03125f;
        ternary_packed_tensor t = {A, D, packed, sizeof packed, scales, A * D / 128};
        uint8_t *raw = NULL;
        size_t n = 0;
        char e[256];
        if (!ternary_serialize_ptn1(&t, &raw, &n, e, sizeof e)) {
            pchie_err_set(err, "%s", e);
            ok = false;
            break;
        }
        uint8_t sh[32];
        char hx[65], h[160], fn[32];
        pchie_sha256(raw, n, sh);
        pchie_hex(sh, 32, hx);
        names(k, h, NULL);
        snprintf(fn, sizeof fn, "tensor-%02d.ptn", k);
        snprintf(path, sizeof path, "%s/%s", dir, fn);
        FILE *p = fopen(path, "wb");
        if (!p)
            ok = false;
        else {
            ok = fwrite(raw, 1, n, p) == n;
            ok = (fclose(p) == 0) && ok;
        }
        free(raw);
        fprintf(f, "%s\t%s\t%s\n", h, hx, fn);
    }
    ok = !ferror(f) && ok;
    ok = (fclose(f) == 0) && ok;
    if (!ok && !err->msg[0]) pchie_err_set(err, "cannot write synthetic fixture");
    return ok;
}
