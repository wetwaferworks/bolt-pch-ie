/* Bolt PCHIE (C port) - Nemo View ASCII observations. See include/pchie_c/ascii_obs.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/ascii_obs.h"
#include "pchie_c/research.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *cs(const pchie_buf *b) { return b->data ? (const char *)b->data : ""; }
static bool beq(const pchie_buf *b, const char *s) { const size_t n = strlen(s); return b->len == n && (!n || !memcmp(b->data, s, n)); }
static bool bset(pchie_buf *b, const void *p, size_t n) { b->len = 0; return pchie_buf_append(b, p, n) && (b->data || pchie_buf_reserve(b, 1)); }

#define CAP_FIELDS(X) X(format) X(view) X(ramp) X(palette) X(lut_sha) X(glyph) X(fg) X(depth) X(cls) X(sha256)
void pchie_ascii_capture_init(pchie_ascii_capture *c) {
    memset(c, 0, sizeof *c);
#define I(f) pchie_buf_init(&c->f);
    CAP_FIELDS(I)
#undef I
}
void pchie_ascii_capture_free(pchie_ascii_capture *c) {
#define F(f) pchie_buf_free(&c->f);
    CAP_FIELDS(F)
#undef F
}
bool pchie_ascii_capture_copy(pchie_ascii_capture *d, const pchie_ascii_capture *s) {
    bool ok = true;
#define C(f) ok = ok && bset(&d->f, cs(&s->f), s->f.len);
    CAP_FIELDS(C)
#undef C
    d->cols = s->cols;
    d->rows = s->rows;
    d->rle = s->rle;
    d->cam_yaw = s->cam_yaw;
    d->cam_pitch = s->cam_pitch;
    return ok;
}
#define VIEW_FIELDS(X) X(view) X(glyph) X(fg) X(depth) X(cls) X(sha256)
void pchie_ascii_view_init(pchie_ascii_view *v) {
    memset(v, 0, sizeof *v);
#define I(f) pchie_buf_init(&v->f);
    VIEW_FIELDS(I)
#undef I
}
void pchie_ascii_view_free(pchie_ascii_view *v) {
#define F(f) pchie_buf_free(&v->f);
    VIEW_FIELDS(F)
#undef F
}
static void view_reset(pchie_ascii_view *v) {
#define R(f) v->f.len = 0;
    VIEW_FIELDS(R)
#undef R
    v->cols = v->rows = 0;
    v->cam_yaw = v->cam_pitch = 0.0;
}

static bool str_field(const mj_value *p, const char *key, pchie_buf *out, pchie_buf *err) {
    const mj_value *v = mj_get(p, key);
    if (!v || v->type != MJ_STRING) { pchie_buf_printf(err, "ascii view: missing text field '%s'", key); return false; }
    return bset(out, v->str, v->str_len);
}
static bool int_field(const mj_value *p, const char *key, int lo, int hi, int *out, pchie_buf *err) {
    const mj_value *v = mj_get(p, key);
    if (!v || v->type != MJ_NUMBER || v->number < lo || v->number > hi || (double)(int)v->number != v->number) {
        pchie_buf_printf(err, "ascii view: bad number field '%s'", key);
        return false;
    }
    *out = (int)v->number;
    return true;
}
bool pchie_capture_from_json(const mj_value *p, pchie_ascii_capture *out, pchie_buf *err) {
    pchie_ascii_capture_free(out);
    pchie_ascii_capture_init(out);
    if (p->type != MJ_OBJECT) { pchie_buf_append_str(err, "ascii view: result is not an object"); return false; }
    if (!str_field(p, "format", &out->format, err) || !str_field(p, "view", &out->view, err) || !str_field(p, "ramp", &out->ramp, err) ||
        !str_field(p, "palette", &out->palette, err) || !str_field(p, "lut_sha", &out->lut_sha, err) ||
        !str_field(p, "glyph", &out->glyph, err) || !str_field(p, "fg", &out->fg, err) || !str_field(p, "depth", &out->depth, err) ||
        !str_field(p, "cls", &out->cls, err) || !str_field(p, "sha256", &out->sha256, err))
        return false;
    if (!int_field(p, "cols", 1, 256, &out->cols, err) || !int_field(p, "rows", 1, 256, &out->rows, err)) return false;
    const mj_value *r = mj_get(p, "rle");
    if (!r || r->type != MJ_BOOL) { pchie_buf_append_str(err, "ascii view: missing field 'rle'"); return false; }
    out->rle = r->boolean;
    const mj_value *cam = mj_get(p, "camera");
    if (cam) {
        out->cam_yaw = mj_num_or(cam, "yaw", 0.0);
        out->cam_pitch = mj_num_or(cam, "pitch", 0.0);
    }
    return true;
}
bool pchie_rle_encode(const char *t, size_t n, pchie_buf *out) {
    if (!pchie_buf_reserve(out, out->len + n + 1)) return false;
    for (size_t i = 0; i < n;) {
        const char c = t[i];
        size_t j = i + 1;
        if (c != '\n')
            while (j < n && t[j] == c) ++j;
        const size_t run = j - i;
        bool ok;
        if (run >= 4) ok = pchie_buf_append(out, &c, 1) && pchie_buf_printf(out, "%zu", run);
        else { ok = true; for (size_t k = 0; ok && k < run; ++k) ok = pchie_buf_append(out, &c, 1); }
        if (!ok) return false;
        i = j;
    }
    return true;
}
bool pchie_rle_decode(const char *r, size_t n, pchie_buf *out) {
    out->len = 0;
    for (size_t i = 0; i < n;) {
        const char c = r[i];
        if (c >= '0' && c <= '9') return false;
        size_t j = i + 1, cnt = 0;
        while (j < n && r[j] >= '0' && r[j] <= '9') {
            cnt = cnt * 10 + (size_t)(r[j] - '0');
            if (cnt > (1u << 20)) return false;
            ++j;
        }
        if (j == i + 1) {
            if (!pchie_buf_append(out, &c, 1)) return false;
        } else {
            if (cnt < 4 || c == '\n') return false;
            if (!pchie_buf_reserve(out, out->len + cnt)) return false;
            memset(out->data + out->len, (unsigned char)c, cnt);
            out->len += cnt;
        }
        i = j;
    }
    return out->data || pchie_buf_reserve(out, 1);
}
bool pchie_ascii_canonical_record(int cols, int rows, const pchie_buf *view, const pchie_buf *lut16, const pchie_buf *glyph,
                                  const pchie_buf *fg, const pchie_buf *depth, const pchie_buf *cls, pchie_buf *o) {
    return pchie_buf_printf(o, "nemo_ascii.v1|%d|%d|", cols, rows) && pchie_buf_append(o, cs(view), view->len) &&
           pchie_buf_append_str(o, "|ramp.v1|pal16.v1|") && pchie_buf_append(o, cs(lut16), lut16->len) &&
           pchie_buf_append(o, "|", 1) && pchie_buf_append(o, cs(glyph), glyph->len) && pchie_buf_append(o, "|", 1) &&
           pchie_buf_append(o, cs(fg), fg->len) && pchie_buf_append(o, "|", 1) && pchie_buf_append(o, cs(depth), depth->len) &&
           pchie_buf_append(o, "|", 1) && pchie_buf_append(o, cs(cls), cls->len);
}
static bool lower_hex(const pchie_buf *s, size_t n) {
    if (s->len != n) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = (char)s->data[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
static bool shaped(const pchie_buf *s, int cols, int rows) {
    if (s->len != (size_t)(cols + 1) * (size_t)rows - 1) return false;
    for (int y = 0; y < rows; ++y) {
        const size_t base = (size_t)y * (size_t)(cols + 1);
        for (int x = 0; x < cols; ++x) {
            const unsigned char c = s->data[base + (size_t)x];
            if (c < 0x20 || c > 0x7e) return false;
        }
        if (y + 1 < rows && s->data[base + (size_t)cols] != '\n') return false;
    }
    return true;
}
bool pchie_verify_capture(const pchie_ascii_capture *c, pchie_ascii_view *out, pchie_buf *err) {
    view_reset(out);
#define BAD(msg) do { pchie_buf_append_str(err, msg); return false; } while (0)
    if (!beq(&c->format, "nemo_ascii.v1")) BAD("ascii view: unknown format");
    if (!beq(&c->ramp, "ramp.v1") || !beq(&c->palette, "pal16.v1")) BAD("ascii view: unknown ramp or palette");
    if (!beq(&c->view, "objects") && !beq(&c->view, "pixels_depth")) BAD("ascii view: unknown view mode");
    if (!lower_hex(&c->lut_sha, 16)) BAD("ascii view: bad depth table id");
    if (!lower_hex(&c->sha256, 64)) BAD("ascii view: bad record hash");
    pchie_buf glyph;
    pchie_buf_init(&glyph);
    if (c->rle) {
        if (!pchie_rle_decode(cs(&c->glyph), c->glyph.len, &glyph)) { pchie_buf_free(&glyph); BAD("ascii view: bad run-length code"); }
    } else if (!bset(&glyph, cs(&c->glyph), c->glyph.len)) {
        pchie_buf_free(&glyph);
        BAD("out of memory");
    }
    for (size_t i = 0; i < glyph.len; ++i)
        if (glyph.data[i] >= '0' && glyph.data[i] <= '9') { pchie_buf_free(&glyph); BAD("ascii view: digits in the glyph rows"); }
    if (!shaped(&glyph, c->cols, c->rows) || !shaped(&c->fg, c->cols, c->rows) || !shaped(&c->depth, c->cols, c->rows) ||
        !shaped(&c->cls, c->cols, c->rows)) {
        pchie_buf_free(&glyph);
        BAD("ascii view: channel shape does not match cols x rows");
    }
    pchie_buf rec;
    pchie_buf_init(&rec);
    char want[65];
    if (!pchie_ascii_canonical_record(c->cols, c->rows, &c->view, &c->lut_sha, &glyph, &c->fg, &c->depth, &c->cls, &rec)) {
        pchie_buf_free(&rec);
        pchie_buf_free(&glyph);
        BAD("out of memory");
    }
    pchie_sha256_hex(cs(&rec), rec.len, want);
    pchie_buf_free(&rec);
    if (memcmp(want, c->sha256.data, 64) != 0) { pchie_buf_free(&glyph); BAD("ascii view: record hash mismatch (fail closed)"); }
    const bool ok = bset(&out->view, cs(&c->view), c->view.len) && bset(&out->fg, cs(&c->fg), c->fg.len) &&
                    bset(&out->depth, cs(&c->depth), c->depth.len) && bset(&out->cls, cs(&c->cls), c->cls.len) &&
                    bset(&out->sha256, cs(&c->sha256), c->sha256.len);
    pchie_buf_swap(&out->glyph, &glyph);
    pchie_buf_free(&glyph);
    if (!ok) BAD("out of memory");
#undef BAD
    out->cols = c->cols;
    out->rows = c->rows;
    out->cam_yaw = c->cam_yaw;
    out->cam_pitch = c->cam_pitch;
    return true;
}
bool pchie_fit_glyph(const pchie_ascii_view *v, int cols, int rows, pchie_buf *out, pchie_buf *err) {
    out->len = 0;
    if (cols <= 0 || rows <= 0 || cols > v->cols || rows > v->rows) { pchie_buf_append_str(err, "ascii view: smaller than its slot"); return false; }
    const int x0 = (v->cols - cols) / 2, y0 = (v->rows - rows) / 2;
    for (int y = 0; y < rows; ++y) {
        if (y && !pchie_buf_append(out, "\n", 1)) return false;
        if (!pchie_buf_append(out, v->glyph.data + (size_t)(y0 + y) * (size_t)(v->cols + 1) + (size_t)x0, (size_t)cols)) return false;
    }
    return true;
}
size_t pchie_ascii_requests(uint32_t ctx, pchie_ascii_request out[3]) {
    const pchie_context_plan p = pchie_context_plan_for(ctx, 160, 48);
    if (!p.fits) return 0;
    for (size_t i = 0; i < p.n_views; ++i) {
        const char *n = p.views[i].name;
        out[i].slot = n;
        out[i].rel = strstr(n, "left") ? 3 : (strstr(n, "right") ? 1 : 0);
        out[i].fovea = !strncmp(n, "fovea", 5);
        out[i].cols = 40;
        out[i].fit_cols = p.views[i].cols;
        out[i].fit_rows = p.views[i].rows;
    }
    return p.n_views;
}
const char *pchie_ascii_legend(void) {
    return "legend: # wall, | door, k key, * light, o pit, E exit, & creature, ~ liquid; other characters are brightness";
}
bool pchie_observation_text(const char *label, const char *g, size_t gl, int cols, int rows, pchie_buf *o) {
    return pchie_buf_printf(o, "view %s (%dx%d):\n", label, cols, rows) && pchie_buf_append(o, g, gl) && pchie_buf_append(o, "\n", 1);
}
static bool quoted(pchie_buf *o, const char *s, size_t n) {
    size_t ql = 0;
    char *q = mj_quote(s, n, &ql);
    if (!q) return false;
    const bool ok = pchie_buf_append(o, q, ql);
    free(q);
    return ok;
}
bool pchie_log_view(pchie_side_log *log, const char *tag, const char *slot, const pchie_ascii_view *v, pchie_buf *err) {
    if (!log->path) return true;
    char gsha[65];
    pchie_sha256_hex(cs(&v->glyph), v->glyph.len, gsha);
    pchie_buf b;
    pchie_buf_init(&b);
    bool ok = pchie_buf_append_str(&b, "{\"format\":\"pchie.ascii_obs.v1\",\"tag\":") && quoted(&b, tag, strlen(tag)) &&
              pchie_buf_append_str(&b, ",\"slot\":") && quoted(&b, slot, strlen(slot)) &&
              pchie_buf_printf(&b, ",\"cols\":%d,\"rows\":%d,\"view\":", v->cols, v->rows) && quoted(&b, cs(&v->view), v->view.len) &&
              pchie_buf_append_str(&b, ",\"record_sha256\":\"") && pchie_buf_append(&b, cs(&v->sha256), v->sha256.len) &&
              pchie_buf_printf(&b, "\",\"glyph_sha256\":\"%s\",", gsha);
    char cam[96];
    snprintf(cam, sizeof cam, "\"yaw_deg\":%.1f,\"pitch_deg\":%.1f", v->cam_yaw, v->cam_pitch);
    ok = ok && pchie_buf_append_str(&b, cam);
    const char *e = "out of memory";
    if (ok) ok = pchie_side_log_append(log, cs(&b), b.len, &e);
    if (!ok) pchie_buf_append_str(err, e);
    pchie_buf_free(&b);
    return ok;
}
