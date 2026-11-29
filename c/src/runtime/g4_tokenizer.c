/* Bolt PCHIE (C port) - Gemma 4 tokenizer (BPE over U+2581-joined code points, byte fallback).
 * Port of Gemma4Tokenizer in src/pchie_gemma4.cpp. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Original implementation: Cortana. */
#include "pchie_c/gemma4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- ids */
void pchie_ids_init(pchie_ids *ids) {
    ids->v = NULL;
    ids->n = ids->cap = 0;
    ids->oom = false;
}
void pchie_ids_free(pchie_ids *ids) {
    free(ids->v);
    pchie_ids_init(ids);
}
bool pchie_ids_push(pchie_ids *ids, int32_t v) {
    if (ids->n == ids->cap) {
        const size_t nc = ids->cap ? ids->cap * 2 : 32;
        int32_t *q = (int32_t *)realloc(ids->v, nc * sizeof(int32_t));
        if (!q) {
            ids->oom = true;
            return false;
        }
        ids->v = q;
        ids->cap = nc;
    }
    ids->v[ids->n++] = v;
    return true;
}

/* ---- string -> id map (open addressing; insert keeps the first value, like emplace) */
static uint64_t hash_bytes(const char *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= (unsigned char)p[i];
        h *= 1099511628211ull;
    }
    return h;
}
static bool strmap_reserve(pchie_strmap *m, size_t n) {
    size_t cap = 64;
    while (cap < n * 2 + 1) cap *= 2;
    m->slots = (pchie_strmap_slot *)calloc(cap, sizeof(pchie_strmap_slot));
    if (!m->slots) return false;
    m->cap = cap;
    m->n = 0;
    return true;
}
static void strmap_emplace(pchie_strmap *m, const char *p, size_t len, int32_t val) {
    size_t i = (size_t)hash_bytes(p, len) & (m->cap - 1);
    while (m->slots[i].used) {
        if (m->slots[i].len == len && (len == 0 || memcmp(m->slots[i].p, p, len) == 0)) return;
        i = (i + 1) & (m->cap - 1);
    }
    m->slots[i].used = true;
    m->slots[i].p = p;
    m->slots[i].len = len;
    m->slots[i].val = val;
    m->n++;
}
static int32_t strmap_find(const pchie_strmap *m, const char *p, size_t len) {
    if (!m->cap) return -1;
    size_t i = (size_t)hash_bytes(p, len) & (m->cap - 1);
    while (m->slots[i].used) {
        if (m->slots[i].len == len && (len == 0 || memcmp(m->slots[i].p, p, len) == 0)) return m->slots[i].val;
        i = (i + 1) & (m->cap - 1);
    }
    return -1;
}

void pchie_g4_tok_init(pchie_g4_tokenizer *t) {
    memset(t, 0, sizeof *t);
    t->bos = 2;
    t->eos = 1;
}
void pchie_g4_tok_free(pchie_g4_tokenizer *t) {
    free(t->index.slots);
    free(t->merge_rank.slots);
    free(t->specials);
    free(t->special_mask);
    pchie_g4_tok_init(t);
}

static int cmp_special(const void *a, const void *b) {
    const pchie_bytes *x = (const pchie_bytes *)a, *y = (const pchie_bytes *)b;
    if (x->len != y->len) return x->len > y->len ? -1 : 1; /* longest first */
    const int c = memcmp(x->p, y->p, x->len);          /* then std::string operator< */
    return c;
}

bool pchie_g4_tok_load(pchie_g4_tokenizer *t, const pchie_gguf *g, pchie_err *err) {
    pchie_g4_tok_free(t);
    const pchie_gguf_key *tk = pchie_gguf_key_find(g, "tokenizer.ggml.tokens");
    if (!tk || !tk->has_str_arr) {
        pchie_err_set(err, "no tokenizer.ggml.tokens");
        return false;
    }
    t->tokens = tk->str_arr;
    t->n_tokens = tk->n_str_arr;
    if (!strmap_reserve(&t->index, t->n_tokens)) goto oom;
    for (size_t i = 0; i < t->n_tokens; ++i) strmap_emplace(&t->index, t->tokens[i].p, t->tokens[i].len, (int32_t)i);
    const pchie_gguf_key *mk = pchie_gguf_key_find(g, "tokenizer.ggml.merges");
    if (!mk || !mk->has_str_arr) {
        pchie_err_set(err, "no tokenizer.ggml.merges");
        return false;
    }
    if (!strmap_reserve(&t->merge_rank, mk->n_str_arr)) goto oom;
    for (size_t i = 0; i < mk->n_str_arr; ++i) strmap_emplace(&t->merge_rank, mk->str_arr[i].p, mk->str_arr[i].len, (int32_t)i);
    t->special_mask = (uint8_t *)calloc(t->n_tokens ? t->n_tokens : 1, 1);
    t->specials = (pchie_bytes *)malloc((t->n_tokens ? t->n_tokens : 1) * sizeof(pchie_bytes));
    if (!t->special_mask || !t->specials) goto oom;
    const pchie_gguf_key *tt = pchie_gguf_key_find(g, "tokenizer.ggml.token_type");
    if (tt && tt->has_num_arr)
        for (size_t i = 0; i < tt->n_num_arr && i < t->n_tokens; ++i) {
            const int ty = (int)tt->num_arr[i];
            const pchie_bytes *s = &t->tokens[i];
            if ((ty == 3 || ty == 4) && s->len > 1 && s->p[0] == '<') t->specials[t->n_specials++] = *s;
            /* Observation contract: 2 unknown, 3 control, 5 unused, and the '<'-prefixed user-defined set
             * that encode() matches are never emitted raw. */
            if (ty == 2 || ty == 3 || ty == 5 || (ty == 4 && s->len > 1 && s->p[0] == '<')) t->special_mask[i] = 1;
        }
    if (t->n_specials) qsort(t->specials, t->n_specials, sizeof(pchie_bytes), cmp_special);
    /* Token ids come from the file: a value that is not a whole number in int32 range is refused. */
    bool ids_ok = true;
    const char *keys[4] = {"tokenizer.ggml.bos_token_id", "tokenizer.ggml.eos_token_id", "tokenizer.ggml.unknown_token_id",
                           "tokenizer.ggml.padding_token_id"};
    const int32_t defs[4] = {2, 1, 3, 0};
    int32_t vals[4];
    for (int k = 0; k < 2; ++k) {
        const pchie_gguf_key *f = pchie_gguf_key_find(g, keys[k]);
        vals[k] = defs[k];
        if (f && f->has_num) {
            const double v = f->num;
            if (!(v >= -1.0 && v <= 2147483647.0) || v != (double)(int64_t)v) ids_ok = false;
            else vals[k] = (int32_t)v;
        }
    }
    t->bos = vals[0];
    t->eos = vals[1];
    if (!ids_ok || t->bos < 0 || (size_t)t->bos >= t->n_tokens || t->eos < 0 || (size_t)t->eos >= t->n_tokens) {
        pchie_err_set(err, "tokenizer bos or eos id outside the vocabulary");
        return false;
    }
    {
        const pchie_gguf_key *f = pchie_gguf_key_find(g, "tokenizer.ggml.add_bos_token");
        int32_t ab = 0;
        if (f && f->has_num) {
            const double v = f->num;
            if (!(v >= -1.0 && v <= 2147483647.0) || v != (double)(int64_t)v) ids_ok = false;
            else ab = (int32_t)v;
        }
        t->add_bos = ab != 0; /* BOS policy */
    }
    for (int k = 2; k < 4; ++k) {
        const pchie_gguf_key *f = pchie_gguf_key_find(g, keys[k]);
        vals[k] = defs[k];
        if (f && f->has_num) {
            const double v = f->num;
            if (!(v >= -1.0 && v <= 2147483647.0) || v != (double)(int64_t)v) ids_ok = false;
            else vals[k] = (int32_t)v;
        }
    }
    vals[0] = t->bos;
    vals[1] = t->eos;
    for (int k = 0; k < 4; ++k)
        if (vals[k] >= 0 && (size_t)vals[k] < t->n_tokens) t->special_mask[vals[k]] = 1;
    if (!ids_ok) {
        pchie_err_set(err, "tokenizer special token id out of range");
        return false;
    }
    return true;
oom:
    pchie_err_set(err, "out of memory loading the tokenizer");
    return false;
}

size_t pchie_g4_tok_special_count(const pchie_g4_tokenizer *t) {
    size_t n = 0;
    for (size_t i = 0; i < t->n_tokens; ++i) n += t->special_mask[i];
    return n;
}
size_t pchie_g4_tok_vocab_size(const pchie_g4_tokenizer *t) {
    return t->n_tokens;
}
bool pchie_g4_tok_is_special(const pchie_g4_tokenizer *t, int32_t id) {
    return id >= 0 && (size_t)id < t->n_tokens && t->special_mask[id] != 0;
}
pchie_bytes pchie_g4_tok_token_text(const pchie_g4_tokenizer *t, int32_t id) {
    static char empty[1] = {0};
    pchie_bytes e = {empty, 0};
    return id >= 0 && (size_t)id < t->n_tokens ? t->tokens[id] : e;
}
int32_t pchie_g4_tok_id_of(const pchie_g4_tokenizer *t, const char *tok, size_t len) {
    return strmap_find(&t->index, tok, len);
}

typedef struct span {
    size_t off, len;
} span;

/* spaces -> U+2581, split into UTF-8 code points, then lowest-rank merges first. */
static bool bpe(const pchie_g4_tokenizer *t, const char *piece, size_t plen, pchie_ids *out, bool forbid_special) {
    bool ok = false;
    char *s = (char *)malloc(plen * 3 + 1);
    span *sym = (span *)malloc((plen * 3 + 1) * sizeof(span));
    char *key = NULL;
    size_t key_cap = 0;
    if (!s || !sym) goto done;
    size_t n = 0;
    for (size_t i = 0; i < plen; ++i) {
        if (piece[i] == ' ') {
            s[n++] = '\xE2';
            s[n++] = '\x96';
            s[n++] = '\x81';
        } else
            s[n++] = piece[i];
    }
    size_t ns = 0;
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)s[i];
        size_t k = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (k > n - i) k = n - i;
        sym[ns].off = i;
        sym[ns].len = k;
        ns++;
        i += k;
    }
    for (;;) {
        int best = -1;
        int32_t best_rank = INT32_MAX;
        for (size_t i = 0; i + 1 < ns; ++i) {
            const size_t kl = sym[i].len + 1 + sym[i + 1].len;
            if (kl > key_cap) {
                char *q = (char *)realloc(key, kl * 2);
                if (!q) goto done;
                key = q;
                key_cap = kl * 2;
            }
            memcpy(key, s + sym[i].off, sym[i].len);
            key[sym[i].len] = ' ';
            memcpy(key + sym[i].len + 1, s + sym[i + 1].off, sym[i + 1].len);
            const int32_t r = strmap_find(&t->merge_rank, key, kl);
            if (r >= 0 && r < best_rank) {
                best_rank = r;
                best = (int)i;
            }
        }
        if (best < 0) break;
        sym[best].len += sym[best + 1].len; /* the two are adjacent in s */
        memmove(&sym[best + 1], &sym[best + 2], (ns - (size_t)best - 2) * sizeof(span));
        ns--;
    }
    for (size_t i = 0; i < ns; ++i) {
        const int32_t id = pchie_g4_tok_id_of(t, s + sym[i].off, sym[i].len);
        if (id >= 0 && !(forbid_special && pchie_g4_tok_is_special(t, id))) {
            if (!pchie_ids_push(out, id)) goto done;
            continue;
        }
        for (size_t j = 0; j < sym[i].len; ++j) { /* byte fallback <0xXX> */
            char buf[8];
            snprintf(buf, sizeof buf, "<0x%02X>", (unsigned char)s[sym[i].off + j]);
            const int32_t b = pchie_g4_tok_id_of(t, buf, strlen(buf));
            if (!pchie_ids_push(out, b >= 0 ? b : 3)) goto done;
        }
    }
    ok = true;
done:
    free(s);
    free(sym);
    free(key);
    if (!ok) out->oom = true;
    return ok;
}

bool pchie_g4_tok_encode(const pchie_g4_tokenizer *t, const char *text, size_t len, bool parse_special, pchie_ids *out) {
    if (!parse_special) { /* observation contract */
        if (len) return bpe(t, text, len, out, true);
        return true;
    }
    size_t i = 0, start = 0;
    while (i < len) {
        bool hit = false;
        if (text[i] == '<')
            for (size_t k = 0; k < t->n_specials; ++k) {
                const pchie_bytes *sp = &t->specials[k];
                if (len - i >= sp->len && memcmp(text + i, sp->p, sp->len) == 0) {
                    if (i > start && !bpe(t, text + start, i - start, out, false)) return false;
                    if (!pchie_ids_push(out, pchie_g4_tok_id_of(t, sp->p, sp->len))) return false;
                    i += sp->len;
                    start = i;
                    hit = true;
                    break;
                }
            }
        if (!hit) ++i;
    }
    if (start < len) return bpe(t, text + start, len - start, out, false);
    return true;
}

bool pchie_g4_tok_encode_with_bos(const pchie_g4_tokenizer *t, const char *text, size_t len, pchie_ids *out) {
    pchie_ids e;
    pchie_ids_init(&e);
    if (!pchie_g4_tok_encode(t, text, len, true, &e)) {
        pchie_ids_free(&e);
        out->oom = true;
        return false;
    }
    bool ok = true;
    if (!t->add_bos) {
        for (size_t r = 0; r < e.n && ok; ++r) ok = pchie_ids_push(out, e.v[r]);
    } else {
        bool had_bos = false;
        size_t w = 0;
        for (size_t r = 0; r < e.n; ++r) {
            if (e.v[r] == t->bos) {
                had_bos = true;
                continue;
            }
            e.v[w++] = e.v[r];
        }
        e.n = w;
        if (had_bos || e.n) ok = pchie_ids_push(out, t->bos);
        for (size_t r = 0; r < e.n && ok; ++r) ok = pchie_ids_push(out, e.v[r]);
    }
    pchie_ids_free(&e);
    return ok;
}

static int hexv(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
bool pchie_g4_tok_decode(const pchie_g4_tokenizer *t, int32_t id, pchie_buf *out) {
    if (id < 0 || (size_t)id >= t->n_tokens) return true;
    const pchie_bytes *s = &t->tokens[id];
    if (s->len == 6 && memcmp(s->p, "<0x", 3) == 0 && s->p[5] == '>') {
        /* Byte-fallback piece, parsed by hand: a malformed piece in the vocabulary must not fail. */
        const int hi = hexv(s->p[3]), lo = hexv(s->p[4]);
        if (hi >= 0 && lo >= 0) {
            const char c = (char)(hi * 16 + lo);
            return pchie_buf_append(out, &c, 1);
        }
    }
    for (size_t i = 0; i < s->len;) {
        if (s->len - i >= 3 && memcmp(s->p + i, "\xE2\x96\x81", 3) == 0) {
            if (!pchie_buf_append(out, " ", 1)) return false;
            i += 3;
        } else {
            if (!pchie_buf_append(out, s->p + i, 1)) return false;
            ++i;
        }
    }
    return true;
}
