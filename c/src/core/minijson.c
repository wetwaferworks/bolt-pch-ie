/* Bolt PCHIE (C port) - MiniJson parser. See include/pchie_c/minijson.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/minijson.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* What the original's buffers cost per element (x64 libstdc++ and MSVC agree): sizeof(MiniJson) and
 * sizeof(std::pair<std::string, MiniJson>). The pointer array of the duplicate check costs a pointer each. */
#define MJ_VALUE_BYTES 96u
#define MJ_MEMBER_BYTES 128u
#define MJ_SSO_CAP 15u

typedef struct {
    mj_limits lim;
    size_t values;
    size_t mem;
    const char *s;
    size_t n;
    const char *err;
} mj_ctx;

mj_limits mj_limits_default(void) {
    mj_limits l = {MJ_MAX_BYTES, MJ_MAX_DEPTH, MJ_MAX_STRING_BYTES, MJ_MAX_ITEMS, MJ_MAX_VALUES, MJ_MAX_MEMORY_BYTES, false};
    return l;
}

static mj_limits clamp(const mj_limits *r) {
    mj_limits l = r ? *r : mj_limits_default();
    if (l.max_bytes == 0 || l.max_bytes > MJ_MAX_BYTES) l.max_bytes = MJ_MAX_BYTES;
    if (l.max_depth <= 0 || l.max_depth > MJ_MAX_DEPTH) l.max_depth = MJ_MAX_DEPTH;
    if (l.max_string_bytes == 0 || l.max_string_bytes > MJ_MAX_STRING_BYTES) l.max_string_bytes = MJ_MAX_STRING_BYTES;
    if (l.max_items == 0 || l.max_items > MJ_MAX_ITEMS) l.max_items = MJ_MAX_ITEMS;
    if (l.max_values == 0 || l.max_values > MJ_MAX_VALUES) l.max_values = MJ_MAX_VALUES;
    if (l.max_memory_bytes == 0 || l.max_memory_bytes > MJ_MAX_MEMORY_BYTES) l.max_memory_bytes = MJ_MAX_MEMORY_BYTES;
    return l;
}

static void value_init(mj_value *v) {
    memset(v, 0, sizeof *v);
    v->type = MJ_NULL;
    v->str_cap_ = MJ_SSO_CAP;
}

void mj_free(mj_value *v) {
    if (!v) return;
    for (size_t k = 0; k < v->arr_len; ++k) mj_free(&v->arr[k]);
    for (size_t k = 0; k < v->obj_len; ++k) {
        free(v->obj[k].key);
        mj_free(&v->obj[k].value);
    }
    free(v->str);
    free(v->arr);
    free(v->obj);
    value_init(v);
}

static bool charge(mj_ctx *cx, size_t bytes) {
    if (bytes > cx->lim.max_memory_bytes - cx->mem) {
        cx->err = "json: memory ceiling";
        return false;
    }
    cx->mem += bytes;
    return true;
}

static void *oom(mj_ctx *cx) {
    cx->err = "json: out of memory";
    return NULL;
}

/* room_for_one: doubling under our own reserve, charged exactly. */
static bool room_for_one(void **buf, size_t len, size_t *cap, size_t es_charge, size_t es_real, mj_ctx *cx) {
    if (len < *cap) return true;
    size_t ncap = *cap ? *cap * 2 : 4;
    if (ncap > cx->lim.max_items) ncap = cx->lim.max_items;
    if (ncap <= len) ncap = len + 1;
    if (ncap > (cx->lim.max_memory_bytes - cx->mem) / es_charge) {
        cx->err = "json: memory ceiling";
        return false;
    }
    cx->mem += ncap * es_charge;
    void *p = realloc(*buf, ncap * es_real);
    if (!p) return oom(cx) != NULL;
    *buf = p;
    *cap = ncap;
    return true;
}

/* room for up to 4 more bytes (one UTF-8 sequence); models std::string::reserve on libstdc++. */
static bool room_for_bytes(char **o, size_t len, size_t *cap, mj_ctx *cx) {
    if (len + 4 <= *cap) return true;
    size_t ncap = *cap * 2;
    if (ncap < 32) ncap = 32;
    if (ncap > cx->lim.max_string_bytes + 8) ncap = cx->lim.max_string_bytes + 8;
    if (ncap < len + 4) ncap = len + 4;
    if (!charge(cx, ncap + 1)) return false;
    size_t real = ncap;
    if (real > *cap && real < 2 * *cap) real = 2 * *cap; /* libstdc++ _M_create grows at least 2x */
    char *p = realloc(*o, real + 1);
    if (!p) return oom(cx) != NULL;
    if (!*o) p[0] = 0;
    *o = p;
    *cap = real;
    return true;
}

typedef struct {
    const char *p;
    size_t n;
} mj_key;

static int key_cmp(const void *a, const void *b) {
    const mj_key *x = a, *y = b;
    const size_t m = x->n < y->n ? x->n : y->n;
    const int c = m ? memcmp(x->p, y->p, m) : 0;
    if (c) return c;
    return x->n < y->n ? -1 : x->n > y->n ? 1 : 0;
}

static bool has_duplicate_key(const mj_value *v, mj_ctx *cx) {
    const size_t n = v->obj_len;
    if (n <= 16) {
        for (size_t a = 0; a < n; ++a)
            for (size_t b = a + 1; b < n; ++b)
                if (v->obj[a].key_len == v->obj[b].key_len && !memcmp(v->obj[a].key, v->obj[b].key, v->obj[a].key_len)) {
                    cx->err = "json: duplicate key";
                    return true;
                }
        return false;
    }
    if (n > (cx->lim.max_memory_bytes - cx->mem) / sizeof(void *)) {
        cx->err = "json: memory ceiling";
        return true;
    }
    mj_key *keys = malloc(n * sizeof *keys);
    if (!keys) {
        oom(cx);
        return true;
    }
    for (size_t k = 0; k < n; ++k) keys[k] = (mj_key){v->obj[k].key, v->obj[k].key_len};
    qsort(keys, n, sizeof *keys, key_cmp);
    bool dup = false;
    for (size_t k = 1; k < n && !dup; ++k) dup = key_cmp(&keys[k - 1], &keys[k]) == 0;
    free(keys);
    if (dup) cx->err = "json: duplicate key";
    return dup;
}

static void skip_ws(mj_ctx *cx, size_t *i) {
    while (*i < cx->n && (cx->s[*i] == ' ' || cx->s[*i] == '\t' || cx->s[*i] == '\n' || cx->s[*i] == '\r')) ++*i;
}

static bool lit(mj_ctx *cx, size_t *i, const char *w) {
    size_t k = 0;
    while (w[k]) {
        if (*i + k >= cx->n || cx->s[*i + k] != w[k]) return false;
        ++k;
    }
    *i += k;
    return true;
}

static size_t put_utf8(char *o, uint32_t cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool hex4(mj_ctx *cx, size_t *i, uint32_t *v) {
    if (*i + 4 > cx->n) return false;
    *v = 0;
    for (int k = 0; k < 4; ++k) {
        const char c = cx->s[*i + (size_t)k];
        *v <<= 4;
        if (c >= '0' && c <= '9') *v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') *v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') *v |= (uint32_t)(c - 'A' + 10);
        else return false;
    }
    *i += 4;
    return true;
}

/* Decodes a string literal into a fresh buffer. *o stays NULL for an empty string that never grew. */
static bool string_lit(mj_ctx *cx, size_t *i, char **o, size_t *olen, size_t *ocap) {
    const size_t max_len = cx->lim.max_string_bytes;
    if (*i >= cx->n || cx->s[*i] != '"') {
        cx->err = "json: expected string";
        return false;
    }
    ++*i;
    size_t len = 0;
    while (*i < cx->n) {
        if (len > max_len) {
            cx->err = "json: string too long";
            return false;
        }
        const char c = cx->s[(*i)++];
        if (c == '"') {
            if (len > max_len) {
                cx->err = "json: string too long";
                return false;
            }
            *olen = len;
            if (*o) (*o)[len] = 0;
            return true;
        }
        if ((unsigned char)c < 0x20) {
            cx->err = "json: raw control character in string";
            return false;
        }
        if (!room_for_bytes(o, len, ocap, cx)) return false;
        if (!*o) { /* still inside the inline buffer: keep a real one anyway */
            *o = malloc(MJ_SSO_CAP + 1);
            if (!*o) { oom(cx); return false; }
        }
        if (c != '\\') {
            (*o)[len++] = c;
            continue;
        }
        if (*i >= cx->n) break;
        const char e = cx->s[(*i)++];
        switch (e) {
            case '"': (*o)[len++] = '"'; break;
            case '\\': (*o)[len++] = '\\'; break;
            case '/': (*o)[len++] = '/'; break;
            case 'b': (*o)[len++] = '\b'; break;
            case 'f': (*o)[len++] = '\f'; break;
            case 'n': (*o)[len++] = '\n'; break;
            case 'r': (*o)[len++] = '\r'; break;
            case 't': (*o)[len++] = '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(cx, i, &cp)) {
                    cx->err = "json: bad \\u escape";
                    return false;
                }
                if (cp >= 0xDC00 && cp < 0xE000) {
                    cx->err = "json: unpaired low surrogate";
                    return false;
                }
                if (cp >= 0xD800 && cp < 0xDC00) {
                    bool paired = false;
                    if (*i + 6 <= cx->n && cx->s[*i] == '\\' && cx->s[*i + 1] == 'u') {
                        size_t j = *i + 2;
                        uint32_t lo = 0;
                        if (hex4(cx, &j, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            *i = j;
                            paired = true;
                        }
                    }
                    if (!paired) {
                        cx->err = "json: unpaired high surrogate";
                        return false;
                    }
                }
                len += put_utf8(*o + len, cp);
                break;
            }
            default:
                cx->err = "json: bad escape";
                return false;
        }
    }
    cx->err = "json: unterminated string";
    return false;
}

/* RFC 8259 number, read like std::from_chars: correctly rounded, and out of range (an error) when the result is
 * infinite or rounds to zero from a nonzero mantissa. */
static bool number(mj_ctx *cx, const char *num, size_t num_len, double *out) {
    size_t k = 0;
    bool good = true, nonzero = false;
    if (k < num_len && num[k] == '-') ++k;
    size_t d0 = k;
    if (k < num_len && num[k] == '0') ++k;
    else { while (k < num_len && num[k] >= '0' && num[k] <= '9') ++k; good = k > d0; }
    for (size_t t = d0; t < k; ++t) nonzero |= num[t] != '0';
    if (good && k < num_len && num[k] == '.') {
        d0 = ++k;
        while (k < num_len && num[k] >= '0' && num[k] <= '9') { nonzero |= num[k] != '0'; ++k; }
        good = k > d0;
    }
    if (good && k < num_len && (num[k] == 'e' || num[k] == 'E')) {
        ++k;
        if (k < num_len && (num[k] == '+' || num[k] == '-')) ++k;
        d0 = k;
        while (k < num_len && num[k] >= '0' && num[k] <= '9') ++k;
        good = k > d0;
    }
    good = good && k == num_len;
    if (!good) return false;
    /* strtod needs a terminated token; it never sees the bytes after it. Not charged (from_chars isn't either). */
    char small[128];
    char *buf = num_len < sizeof small ? small : malloc(num_len + 1);
    if (!buf) { oom(cx); return false; }
    memcpy(buf, num, num_len);
    buf[num_len] = 0;
    char *end = NULL;
    const double d = strtod(buf, &end);
    const bool full = end == buf + num_len;
    if (buf != small) free(buf);
    if (!full || isinf(d) || (d == 0.0 && nonzero)) return false;
    *out = d;
    return true;
}

static bool value(mj_ctx *cx, size_t *i, mj_value *v, int depth) {
    if (depth > cx->lim.max_depth) {
        cx->err = "json: too deep";
        return false;
    }
    if (++cx->values > cx->lim.max_values) {
        cx->err = "json: too many values";
        return false;
    }
    skip_ws(cx, i);
    if (*i >= cx->n) {
        cx->err = "json: unexpected end";
        return false;
    }
    const char c = cx->s[*i];
    if (c == '{') {
        v->type = MJ_OBJECT;
        ++*i;
        skip_ws(cx, i);
        if (*i < cx->n && cx->s[*i] == '}') {
            ++*i;
            return true;
        }
        for (;;) {
            skip_ws(cx, i);
            if (v->obj_len >= cx->lim.max_items) {
                cx->err = "json: too many keys in one object";
                return false;
            }
            char *key = NULL;
            size_t key_len = 0, key_cap = MJ_SSO_CAP;
            if (!string_lit(cx, i, &key, &key_len, &key_cap)) { free(key); return false; }
            skip_ws(cx, i);
            if (*i >= cx->n || cx->s[*i] != ':') {
                free(key);
                cx->err = "json: expected ':'";
                return false;
            }
            ++*i;
            mj_value child;
            value_init(&child);
            if (!value(cx, i, &child, depth + 1) ||
                !room_for_one((void **)&v->obj, v->obj_len, &v->obj_cap_, MJ_MEMBER_BYTES, sizeof(mj_member), cx)) {
                free(key);
                mj_free(&child);
                return false;
            }
            if (!key) { key = calloc(1, 1); if (!key) { mj_free(&child); oom(cx); return false; } }
            v->obj[v->obj_len].key = key;
            v->obj[v->obj_len].key_len = key_len;
            v->obj[v->obj_len].value = child;
            v->obj_len++;
            skip_ws(cx, i);
            if (*i < cx->n && cx->s[*i] == ',') {
                ++*i;
                continue;
            }
            if (*i < cx->n && cx->s[*i] == '}') {
                ++*i;
                return !(cx->lim.reject_duplicate_keys && has_duplicate_key(v, cx));
            }
            cx->err = "json: expected ',' or '}'";
            return false;
        }
    }
    if (c == '[') {
        v->type = MJ_ARRAY;
        ++*i;
        skip_ws(cx, i);
        if (*i < cx->n && cx->s[*i] == ']') {
            ++*i;
            return true;
        }
        for (;;) {
            if (v->arr_len >= cx->lim.max_items) {
                cx->err = "json: too many items in one array";
                return false;
            }
            mj_value child;
            value_init(&child);
            if (!value(cx, i, &child, depth + 1) ||
                !room_for_one((void **)&v->arr, v->arr_len, &v->arr_cap_, MJ_VALUE_BYTES, sizeof(mj_value), cx)) {
                mj_free(&child);
                return false;
            }
            v->arr[v->arr_len++] = child;
            skip_ws(cx, i);
            if (*i < cx->n && cx->s[*i] == ',') {
                ++*i;
                continue;
            }
            if (*i < cx->n && cx->s[*i] == ']') {
                ++*i;
                return true;
            }
            cx->err = "json: expected ',' or ']'";
            return false;
        }
    }
    if (c == '"') {
        v->type = MJ_STRING;
        if (!string_lit(cx, i, &v->str, &v->str_len, &v->str_cap_)) return false;
        if (!v->str) { v->str = calloc(1, 1); if (!v->str) { oom(cx); return false; } }
        return true;
    }
    if (lit(cx, i, "true")) { v->type = MJ_BOOL; v->boolean = true; return true; }
    if (lit(cx, i, "false")) { v->type = MJ_BOOL; v->boolean = false; return true; }
    if (lit(cx, i, "null")) { v->type = MJ_NULL; return true; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        size_t j = *i;
        if (cx->s[j] == '-') ++j;
        while (j < cx->n && ((cx->s[j] >= '0' && cx->s[j] <= '9') || cx->s[j] == '.' || cx->s[j] == 'e' ||
                             cx->s[j] == 'E' || cx->s[j] == '+' || cx->s[j] == '-'))
            ++j;
        v->type = MJ_NUMBER;
        if (!number(cx, cx->s + *i, j - *i, &v->number)) {
            if (!cx->err) cx->err = "json: bad number";
            return false;
        }
        *i = j;
        return true;
    }
    cx->err = "json: unexpected character";
    return false;
}

bool mj_parse(const char *text, size_t len, mj_value *out, const char **err, const mj_limits *lim) {
    static const char *sink;
    if (!err) err = &sink;
    mj_ctx cx = {clamp(lim), 0, 0, text, len, NULL};
    value_init(out);
    if (len > cx.lim.max_bytes) {
        *err = "json: input too large";
        return false;
    }
    size_t i = 0;
    bool ok = value(&cx, &i, out, 0);
    if (ok) {
        skip_ws(&cx, &i);
        if (i != len) { cx.err = "json: trailing characters"; ok = false; }
    }
    if (!ok) {
        mj_free(out);
        *err = cx.err;
        return false;
    }
    return true;
}

const mj_value *mj_get(const mj_value *v, const char *key) {
    if (!v || v->type != MJ_OBJECT) return NULL;
    const size_t n = strlen(key);
    for (size_t k = 0; k < v->obj_len; ++k)
        if (v->obj[k].key_len == n && !memcmp(v->obj[k].key, key, n)) return &v->obj[k].value;
    return NULL;
}
bool mj_is_true(const mj_value *v, const char *key) {
    const mj_value *x = mj_get(v, key);
    return x && x->type == MJ_BOOL && x->boolean;
}
double mj_num_or(const mj_value *v, const char *key, double dflt) {
    const mj_value *x = mj_get(v, key);
    return (x && x->type == MJ_NUMBER) ? x->number : dflt;
}
const char *mj_str_or(const mj_value *v, const char *key, const char *dflt) {
    const mj_value *x = mj_get(v, key);
    return (x && x->type == MJ_STRING) ? x->str : dflt;
}

char *mj_quote(const char *s, size_t len, size_t *out_len) {
    static const char hex[] = "0123456789abcdef";
    char *o = malloc(len * 6 + 3);
    if (!o) return NULL;
    size_t n = 0;
    o[n++] = '"';
    for (size_t k = 0; k < len; ++k) {
        const unsigned char c = (unsigned char)s[k];
        switch (c) {
            case '"': o[n++] = '\\'; o[n++] = '"'; break;
            case '\\': o[n++] = '\\'; o[n++] = '\\'; break;
            case '\n': o[n++] = '\\'; o[n++] = 'n'; break;
            case '\r': o[n++] = '\\'; o[n++] = 'r'; break;
            case '\t': o[n++] = '\\'; o[n++] = 't'; break;
            default:
                if (c < 0x20) {
                    memcpy(o + n, "\\u00", 4); n += 4;
                    o[n++] = hex[c >> 4];
                    o[n++] = hex[c & 15];
                } else {
                    o[n++] = (char)c;
                }
        }
    }
    o[n++] = '"';
    o[n] = 0;
    if (out_len) *out_len = n;
    return o;
}
