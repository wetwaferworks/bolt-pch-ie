/* Bolt PCHIE (C port) - read-only GGUF v3 reader. Port of src/pchie_gguf.cpp.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* fseeko / ftello under -std=c11 */
#endif
#include "pchie_c/gguf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t pchie_hash_mix64(uint64_t h, uint64_t val) {
    const uint64_t prime = 1099511628211ULL;
    for (int i = 0; i < 8; ++i) {
        h ^= (val >> (i * 8)) & 0xFFULL;
        h *= prime;
    }
    return h;
}

static uint64_t tell64(FILE *f) {
#if defined(_WIN32)
    const long long p = _ftelli64(f);
#else
    const off_t p = ftello(f);
#endif
    return p < 0 ? ~0ull : (uint64_t)p;
}
static uint64_t file_length(FILE *f) {
#if defined(_WIN32)
    const long long cur = _ftelli64(f);
    if (cur < 0 || _fseeki64(f, 0, SEEK_END) != 0) return 0;
    const long long end = _ftelli64(f);
    if (_fseeki64(f, cur, SEEK_SET) != 0) return 0;
#else
    const off_t cur = ftello(f);
    if (cur < 0 || fseeko(f, 0, SEEK_END) != 0) return 0;
    const off_t end = ftello(f);
    if (fseeko(f, cur, SEEK_SET) != 0) return 0;
#endif
    return end < 0 ? 0 : (uint64_t)end;
}

typedef struct reader {
    FILE *f;
    bool ok, oom;
    uint64_t size;
} reader;

static void rd(reader *r, void *v, size_t n) {
    memset(v, 0, n);
    if (fread(v, n, 1, r->f) != 1) r->ok = false;
}
static uint64_t rd_u64(reader *r) {
    uint64_t v;
    rd(r, &v, 8);
    return v;
}
static uint32_t rd_u32(reader *r) {
    uint32_t v;
    rd(r, &v, 4);
    return v;
}
static uint64_t left(const reader *r) {
    const uint64_t p = tell64(r->f);
    return (p == ~0ull || p > r->size) ? 0 : r->size - p;
}
/* Reader::str: a length past the end of the file is malformed, not a big string. */
static pchie_bytes rd_str(reader *r) {
    pchie_bytes s = {NULL, 0};
    const uint64_t n = rd_u64(r);
    if (!r->ok || n > (1ull << 24) || n > left(r)) {
        r->ok = false;
        return s;
    }
    s.p = (char *)malloc((size_t)n + 1);
    if (!s.p) {
        r->ok = false;
        r->oom = true;
        return s;
    }
    s.len = (size_t)n;
    if (n && fread(s.p, 1, (size_t)n, r->f) != n) r->ok = false;
    s.p[n] = 0;
    return s;
}
static double read_num(reader *r, uint32_t t) {
    union {
        uint8_t u8;
        int8_t i8;
        uint16_t u16;
        int16_t i16;
        uint32_t u32;
        int32_t i32;
        float f;
        uint64_t u64;
        int64_t i64;
        double d;
    } v;
    switch (t) {
    case 0: rd(r, &v.u8, 1); return v.u8;
    case 1: rd(r, &v.i8, 1); return v.i8;
    case 2: rd(r, &v.u16, 2); return v.u16;
    case 3: rd(r, &v.i16, 2); return v.i16;
    case 4: rd(r, &v.u32, 4); return v.u32;
    case 5: rd(r, &v.i32, 4); return v.i32;
    case 6: rd(r, &v.f, 4); return v.f;
    case 7: rd(r, &v.u8, 1); return v.u8;
    case 10: rd(r, &v.u64, 8); return (double)v.u64;
    case 11: rd(r, &v.i64, 8); return (double)v.i64;
    case 12: rd(r, &v.d, 8); return v.d;
    default: r->ok = false; return 0;
    }
}
static const uint32_t k_scalar_size[13] = {1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};

bool pchie_ggml_type_block(uint32_t t, uint64_t *be, uint64_t *bb) {
    uint64_t e = 0, b = 0;
    switch (t) {
    case 0: e = 1; b = 4; break;     /* F32 */
    case 1: e = 1; b = 2; break;     /* F16 */
    case 2: e = 32; b = 18; break;   /* Q4_0 */
    case 3: e = 32; b = 20; break;   /* Q4_1 */
    case 6: e = 32; b = 22; break;   /* Q5_0 */
    case 7: e = 32; b = 24; break;   /* Q5_1 */
    case 8: e = 32; b = 34; break;   /* Q8_0 */
    case 9: e = 32; b = 36; break;   /* Q8_1 */
    case 10: e = 256; b = 84; break;  /* Q2_K */
    case 11: e = 256; b = 110; break; /* Q3_K */
    case 12: e = 256; b = 144; break; /* Q4_K */
    case 13: e = 256; b = 176; break; /* Q5_K */
    case 14: e = 256; b = 210; break; /* Q6_K */
    case 15: e = 256; b = 292; break; /* Q8_K */
    case 24: e = 1; b = 1; break;     /* I8 */
    case 25: e = 1; b = 2; break;     /* I16 */
    case 26: e = 1; b = 4; break;     /* I32 */
    case 27: e = 1; b = 8; break;     /* I64 */
    case 28: e = 1; b = 8; break;     /* F64 */
    case 30: e = 1; b = 2; break;     /* BF16 */
    /* The importance and ternary quant blocks, so their tensors are size-checked too. */
    case 16: e = 256; b = 66; break;  /* IQ2_XXS */
    case 17: e = 256; b = 74; break;  /* IQ2_XS */
    case 18: e = 256; b = 98; break;  /* IQ3_XXS */
    case 19: e = 256; b = 50; break;  /* IQ1_S */
    case 20: e = 32; b = 18; break;   /* IQ4_NL */
    case 21: e = 256; b = 110; break; /* IQ3_S */
    case 22: e = 256; b = 82; break;  /* IQ2_S */
    case 23: e = 256; b = 136; break; /* IQ4_XS */
    case 29: e = 256; b = 56; break;  /* IQ1_M */
    case 34: e = 256; b = 54; break;  /* TQ1_0 */
    case 35: e = 256; b = 66; break;  /* TQ2_0 */
    case 39: e = 32; b = 17; break;   /* MXFP4 */
    default: *be = 0; *bb = 0; return false;
    }
    *be = e;
    *bb = b;
    return true;
}

const char *pchie_ggml_type_name(uint32_t t) {
    switch (t) {
    case 0: return "F32";
    case 1: return "F16";
    case 2: return "Q4_0";
    case 8: return "Q8_0";
    case 12: return "Q4_K";
    case 14: return "Q6_K";
    case 30: return "BF16";
    default: return "other";
    }
}

void pchie_gguf_init(pchie_gguf *g) {
    memset(g, 0, sizeof *g);
    g->alignment = 32;
}

static void key_free(pchie_gguf_key *k) {
    free(k->key.p);
    free(k->str.p);
    for (size_t i = 0; i < k->n_str_arr; ++i) free(k->str_arr[i].p);
    free(k->str_arr);
    free(k->num_arr);
}
void pchie_gguf_free(pchie_gguf *g) {
    for (size_t i = 0; i < g->n_keys; ++i) key_free(&g->keys[i]);
    free(g->keys);
    for (size_t i = 0; i < g->n_tensors; ++i) free(g->tensors[i].name.p);
    free(g->tensors);
    pchie_gguf_init(g);
}

static bool bytes_eq(const pchie_bytes *a, const char *p, size_t n) {
    return a->len == n && (n == 0 || memcmp(a->p, p, n) == 0);
}
const pchie_gguf_key *pchie_gguf_key_find(const pchie_gguf *g, const char *key) {
    const size_t n = strlen(key);
    for (size_t i = 0; i < g->n_keys; ++i)
        if (bytes_eq(&g->keys[i].key, key, n)) return &g->keys[i];
    return NULL;
}
/* std::map operator[]: the existing slot, or a new one. Takes ownership of key. */
static pchie_gguf_key *key_slot(pchie_gguf *g, pchie_bytes *key, reader *r) {
    for (size_t i = 0; i < g->n_keys; ++i)
        if (bytes_eq(&g->keys[i].key, key->p, key->len)) {
            free(key->p);
            key->p = NULL;
            return &g->keys[i];
        }
    if (g->n_keys == g->cap_keys) {
        const size_t nc = g->cap_keys ? g->cap_keys * 2 : 64;
        pchie_gguf_key *k = (pchie_gguf_key *)realloc(g->keys, nc * sizeof *k);
        if (!k) {
            free(key->p);
            key->p = NULL;
            r->ok = false;
            r->oom = true;
            return NULL;
        }
        g->keys = k;
        g->cap_keys = nc;
    }
    pchie_gguf_key *k = &g->keys[g->n_keys++];
    memset(k, 0, sizeof *k);
    k->key = *key;
    key->p = NULL;
    return k;
}
static bool grow(void **p, size_t *cap, size_t want, size_t elem) {
    if (want <= *cap) return true;
    size_t nc = *cap ? *cap : 16;
    while (nc < want) nc *= 2;
    void *q = realloc(*p, nc * elem);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}
static bool mul_ok(uint64_t a, uint64_t b, uint64_t *out) {
    if (a != 0 && b > ~0ull / a) return false;
    *out = a * b;
    return true;
}

static bool open_impl(pchie_gguf *g, FILE *f, pchie_err *err) {
    g->file_size = file_length(f);
    if (g->file_size < 24) {
        pchie_err_set(err, "truncated or malformed GGUF");
        return false;
    }
    reader r = {f, true, false, g->file_size};
    if (rd_u32(&r) != 0x46554747u) {
        pchie_err_set(err, "bad magic");
        return false;
    }
    g->version = rd_u32(&r);
    if (g->version != 3) {
        pchie_err_set(err, "unsupported GGUF version");
        return false;
    }
    const uint64_t nt = rd_u64(&r), nk = rd_u64(&r);
    /* Each metadata entry needs at least 12 bytes (key length + type), each tensor entry at least 24. */
    if (!r.ok || nk > left(&r) / 12 || nt > left(&r) / 24 || nt > (1ull << 20) || nk > (1ull << 20)) {
        pchie_err_set(err, "GGUF header counts exceed the file");
        return false;
    }
    for (uint64_t i = 0; i < nk && r.ok; ++i) {
        pchie_bytes key = rd_str(&r);
        const uint32_t t = rd_u32(&r);
        if (!r.ok) {
            free(key.p);
            break;
        }
        if (t == 8) {
            pchie_bytes s = rd_str(&r);
            pchie_gguf_key *k = key_slot(g, &key, &r);
            if (!k) {
                free(s.p);
                break;
            }
            free(k->str.p);
            k->str = s;
            k->has_str = true;
        } else if (t == 9) {
            const uint32_t et = rd_u32(&r);
            const uint64_t n = rd_u64(&r);
            if (!r.ok) {
                free(key.p);
                break;
            }
            pchie_gguf_key *k = key_slot(g, &key, &r);
            if (!k) break;
            k->arr_len = n;
            k->has_arr_len = true;
            if (n > (1ull << 26)) {
                r.ok = false;
                break;
            }
            if (et == 8) {
                if (n > left(&r) / 8) { /* every string carries an 8-byte length */
                    r.ok = false;
                    break;
                }
                k->has_str_arr = true;
                if (!grow((void **)&k->str_arr, &k->cap_str_arr, k->n_str_arr + (size_t)n, sizeof(pchie_bytes))) {
                    r.ok = false;
                    r.oom = true;
                    break;
                }
                for (uint64_t j = 0; j < n && r.ok; ++j) k->str_arr[k->n_str_arr++] = rd_str(&r);
            } else if (et < 13 && k_scalar_size[et]) {
                if (n > left(&r) / k_scalar_size[et]) {
                    r.ok = false;
                    break;
                }
                k->has_num_arr = true;
                if (!grow((void **)&k->num_arr, &k->cap_num_arr, k->n_num_arr + (size_t)n, sizeof(double))) {
                    r.ok = false;
                    r.oom = true;
                    break;
                }
                for (uint64_t j = 0; j < n && r.ok; ++j) k->num_arr[k->n_num_arr++] = read_num(&r, et);
            } else
                r.ok = false;
        } else {
            const double v = read_num(&r, t);
            pchie_gguf_key *k = key_slot(g, &key, &r);
            if (!k) break;
            k->num = v;
            k->has_num = true;
        }
    }
    if (r.oom) {
        pchie_err_set(err, "out of memory reading the GGUF");
        return false;
    }
    if (!r.ok) {
        pchie_err_set(err, "truncated or malformed GGUF");
        return false;
    }
    const pchie_gguf_key *al = pchie_gguf_key_find(g, "general.alignment");
    if (al && al->has_num) {
        const double a = al->num;
        if (!(a >= 1.0 && a <= (double)(1u << 20)) || a != (double)(uint64_t)a) {
            pchie_err_set(err, "GGUF alignment out of range");
            return false;
        }
        g->alignment = (uint64_t)a;
    }
    if (g->alignment == 0 || (g->alignment & (g->alignment - 1)) != 0) {
        pchie_err_set(err, "GGUF alignment must be a nonzero power of two");
        return false;
    }
    if (nt > left(&r) / 24) {
        pchie_err_set(err, "GGUF tensor count exceeds the file");
        return false;
    }
    g->tensors = (pchie_gguf_tensor *)calloc(nt ? (size_t)nt : 1, sizeof(pchie_gguf_tensor));
    if (!g->tensors) {
        pchie_err_set(err, "out of memory reading the GGUF");
        return false;
    }
    g->n_tensors = (size_t)nt;
    for (size_t i = 0; i < g->n_tensors; ++i) {
        pchie_gguf_tensor *ti = &g->tensors[i];
        if (!r.ok) break;
        ti->name = rd_str(&r);
        const uint32_t nd = rd_u32(&r);
        if (!r.ok || nd == 0 || nd > 4) {
            r.ok = false;
            break;
        }
        ti->n_dims = nd;
        for (uint32_t d = 0; d < nd; ++d) ti->dims[d] = rd_u64(&r);
        ti->type = rd_u32(&r);
        ti->offset = rd_u64(&r);
    }
    if (r.oom) {
        pchie_err_set(err, "out of memory reading the GGUF");
        return false;
    }
    if (!r.ok) {
        pchie_err_set(err, "truncated or malformed GGUF");
        return false;
    }
    const uint64_t pos = tell64(f);
    if (pos == ~0ull || pos > g->file_size) {
        pchie_err_set(err, "truncated or malformed GGUF");
        return false;
    }
    g->data_offset = (pos + g->alignment - 1) / g->alignment * g->alignment;
    if (g->data_offset < pos || g->data_offset > g->file_size) {
        pchie_err_set(err, "GGUF data section starts past the end of the file");
        return false;
    }
    const uint64_t data_size = g->file_size - g->data_offset;
    for (size_t i = 0; i < g->n_tensors; ++i) {
        pchie_gguf_tensor *ti = &g->tensors[i];
        const char *nm = ti->name.p ? ti->name.p : "";
        uint64_t n = 1;
        for (uint32_t d = 0; d < ti->n_dims; ++d)
            if (ti->dims[d] == 0 || !mul_ok(n, ti->dims[d], &n)) {
                pchie_err_set(err, "GGUF tensor %s: bad shape", nm);
                return false;
            }
        ti->n_elements = n;
        if (ti->offset % g->alignment != 0) {
            pchie_err_set(err, "GGUF tensor %s: offset is not aligned", nm);
            return false;
        }
        if (ti->offset > data_size) {
            pchie_err_set(err, "GGUF tensor %s: offset past the end of the file", nm);
            return false;
        }
        uint64_t be = 0, bb = 0;
        /* A tensor whose size cannot be known could hide an overlap or run past the end of the
         * file, so it is refused, as the ternary reader does (code review M7, Dec 7, 2026). */
        if (!pchie_ggml_type_block(ti->type, &be, &bb)) {
            pchie_err_set(err, "GGUF tensor %s: unknown ggml type %u, so its size cannot be checked", nm, (unsigned)ti->type);
            return false;
        }
        {
            if (ti->dims[0] % be != 0) {
                pchie_err_set(err, "GGUF tensor %s: row is not a whole number of blocks", nm);
                return false;
            }
            uint64_t bytes = 0;
            if (!mul_ok(n / be, bb, &bytes)) {
                pchie_err_set(err, "GGUF tensor %s: size overflows", nm);
                return false;
            }
            if (bytes > data_size - ti->offset) {
                pchie_err_set(err, "GGUF tensor %s: extends past the end of the file", nm);
                return false;
            }
            ti->nbytes = bytes;
            ti->size_known = true;
        }
    }
    return true;
}

bool pchie_gguf_open(pchie_gguf *g, const char *path, pchie_err *err) {
    pchie_gguf_free(g);
    FILE *f = fopen(path, "rb");
    if (!f) {
        pchie_err_set(err, "cannot open %s", path);
        return false;
    }
    const bool ok = open_impl(g, f, err);
    fclose(f);
    return ok;
}

const pchie_gguf_tensor *pchie_gguf_find(const pchie_gguf *g, const char *name) {
    const size_t n = strlen(name);
    for (size_t i = 0; i < g->n_tensors; ++i)
        if (bytes_eq(&g->tensors[i].name, name, n)) return &g->tensors[i];
    return NULL;
}

uint64_t pchie_gguf_directory_digest(const pchie_gguf *g) {
    uint64_t h = PCHIE_FNV_OFFSET;
    for (size_t i = 0; i < g->n_tensors; ++i) {
        const pchie_gguf_tensor *t = &g->tensors[i];
        for (size_t c = 0; c < t->name.len; ++c) h = pchie_hash_mix64(h, (unsigned char)t->name.p[c]);
        for (uint32_t d = 0; d < t->n_dims; ++d) h = pchie_hash_mix64(h, t->dims[d]);
        h = pchie_hash_mix64(h, t->type);
        h = pchie_hash_mix64(h, t->offset);
    }
    return h;
}
