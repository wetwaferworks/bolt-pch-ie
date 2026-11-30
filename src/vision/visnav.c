/* Bolt PCHIE (C port) - visnav pure regions. Port of vision/pchie_lk_visnav.cpp VISNAV_PURE
 * blocks (7227c05). MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/visnav.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const pchie_visnav_seen_word[8] = {"floor", "wall", "pit", "key", "door", "exit", "glow", "unknown"};
const char *const pchie_visnav_rel[4] = {"forward", "right", "back", "left"};
const char *const pchie_visnav_act_word[PCHIE_VISNAV_N_ACT] = {"forward", "right", "back", "left", "take", "open"};

static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
bool pchie_visnav_b64decode(const char *in, size_t n, uint8_t **out, size_t *on) {
    uint8_t *o = malloc(n + 1);
    if (!o) return false;
    size_t no = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = in[i];
        if (c == '=') break;
        const int v = b64val(c);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o[no++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    if (no == 0) { free(o); *out = NULL; *on = 0; return false; }
    *out = o;
    *on = no;
    return true;
}
uint32_t pchie_visnav_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
bool pchie_visnav_png_decode(const uint8_t *png, size_t n, int *w, int *h, uint8_t **rgb, size_t *rgb_n, char *err, size_t err_cap) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (n < 8 || memcmp(png, sig, 8) != 0) { snprintf(err, err_cap, "png signature"); return false; }
    size_t i = 8;
    uint8_t *z = NULL;
    size_t nz = 0, zcap = 0;
    *w = *h = 0;
    while (i + 12 <= n) {
        const uint32_t len = pchie_visnav_be32(&png[i]);
        char type[5];
        memcpy(type, &png[i + 4], 4);
        type[4] = 0;
        if (i + 12 + len > n) { free(z); snprintf(err, err_cap, "png truncated"); return false; }
        const uint8_t *d = &png[i + 8];
        if (strcmp(type, "IHDR") == 0) {
            *w = (int)pchie_visnav_be32(d);
            *h = (int)pchie_visnav_be32(d + 4);
            if (d[8] != 8 || d[9] != 2) { free(z); snprintf(err, err_cap, "png not RGB8"); return false; }
        } else if (strcmp(type, "IDAT") == 0) {
            if (nz + len > zcap) {
                zcap = zcap ? zcap * 2 : 4096;
                if (zcap < nz + len) zcap = nz + len;
                uint8_t *nzp = realloc(z, zcap);
                if (!nzp) { free(z); snprintf(err, err_cap, "png no image"); return false; }
                z = nzp;
            }
            memcpy(z + nz, d, len);
            nz += len;
        } else if (strcmp(type, "IEND") == 0)
            break;
        i += 12 + len;
    }
    if (*w <= 0 || *h <= 0 || nz < 2) { free(z); snprintf(err, err_cap, "png no image"); return false; }
    size_t p = 2;
    uint8_t *raw = NULL;
    size_t nr = 0, rcap = 0;
    for (;;) {
        if (p + 5 > nz) { free(z); free(raw); snprintf(err, err_cap, "zlib truncated"); return false; }
        const uint8_t hd = z[p];
        if (((hd >> 1) & 3) != 0) { free(z); free(raw); snprintf(err, err_cap, "not a stored deflate block"); return false; }
        const uint16_t L = (uint16_t)(z[p + 1] | (z[p + 2] << 8));
        p += 5;
        if (p + L > nz) { free(z); free(raw); snprintf(err, err_cap, "stored block truncated"); return false; }
        if (nr + L > rcap) {
            rcap = rcap ? rcap * 2 : 4096;
            if (rcap < nr + L) rcap = nr + L;
            uint8_t *np = realloc(raw, rcap);
            if (!np) { free(z); free(raw); snprintf(err, err_cap, "png short raw"); return false; }
            raw = np;
        }
        memcpy(raw + nr, z + p, L);
        nr += L;
        p += L;
        if (hd & 1) break;
    }
    free(z);
    const size_t stride = (size_t)(*w) * 3;
    if (nr < (size_t)(*h) * (stride + 1)) { free(raw); snprintf(err, err_cap, "png short raw"); return false; }
    uint8_t *out = malloc((size_t)(*h) * stride);
    if (!out) { free(raw); snprintf(err, err_cap, "png short raw"); return false; }
    for (int y = 0; y < *h; ++y) {
        if (raw[(size_t)y * (stride + 1)] != 0) { free(raw); free(out); snprintf(err, err_cap, "png filter != 0"); return false; }
        memcpy(out + (size_t)y * stride, raw + (size_t)y * (stride + 1) + 1, stride);
    }
    free(raw);
    *rgb = out;
    *rgb_n = (size_t)(*h) * stride;
    return true;
}

void pchie_visnav_enc_defaults(pchie_visnav_enc *c) {
    memset(c, 0, sizeof *c);
    c->band_top[1] = 99; c->band_top[2] = 67; c->band_top[3] = 43; c->band_top[4] = 30;
    c->band_bot[1] = 127; c->band_bot[2] = 99; c->band_bot[3] = 67; c->band_bot[4] = 43;
    c->strip_half = 18;
    c->pit_pct = 25;
    c->lamp_pct = 20;
    c->glass_pct = 30;
    c->lamp_beats_glass = 0;
    static const pchie_visnav_proto d[] = {
        {235, 238, 242, 'F'}, {160, 165, 172, 'F'}, {120, 124, 130, 'F'}, {200, 120, 80, 'F'},
        {36, 46, 75, 'W'}, {48, 59, 94, 'W'}, {27, 34, 56, 'W'},
        {56, 58, 64, 'P'}, {74, 76, 80, 'P'}, {40, 42, 48, 'P'},
        {255, 230, 140, 'L'}, {210, 230, 240, 'G'}, {4, 4, 6, 'S'}
    };
    c->n_protos = (int)(sizeof d / sizeof d[0]);
    memcpy(c->protos, d, sizeof d);
}
bool pchie_visnav_enc_load(pchie_visnav_enc *c, const char *path, char *err, size_t err_cap) {
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(err, err_cap, "cannot open %s", path); return false; }
    pchie_visnav_enc_defaults(c);
    c->n_protos = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        size_t L = strlen(line);
        if (L && (line[L - 1] == '\n' || line[L - 1] == '\r')) line[--L] = 0;
        if (L && line[L - 1] == '\r') line[--L] = 0;
        if (!L || line[0] == '#' || line[0] == ';') continue;
        char key[32] = {0};
        if (sscanf(line, "%31s", key) != 1) continue;
        if (strcmp(key, "proto") == 0) {
            int r, g, b;
            char ch;
            if (sscanf(line, "proto %d %d %d %c", &r, &g, &b, &ch) == 4 && c->n_protos < PCHIE_VISNAV_MAX_PROTO)
                c->protos[c->n_protos++] = (pchie_visnav_proto){r, g, b, ch};
        } else if (strcmp(key, "band") == 0) {
            int i, t, bt;
            if (sscanf(line, "band %d %d %d", &i, &t, &bt) == 3 && i >= 1 && i <= 4) { c->band_top[i] = t; c->band_bot[i] = bt; }
        } else if (strcmp(key, "strip_half") == 0) sscanf(line, "strip_half %d", &c->strip_half);
        else if (strcmp(key, "pit_pct") == 0) sscanf(line, "pit_pct %d", &c->pit_pct);
        else if (strcmp(key, "lamp_pct") == 0) sscanf(line, "lamp_pct %d", &c->lamp_pct);
        else if (strcmp(key, "glass_pct") == 0) sscanf(line, "glass_pct %d", &c->glass_pct);
        else if (strcmp(key, "lamp_beats_glass") == 0) sscanf(line, "lamp_beats_glass %d", &c->lamp_beats_glass);
    }
    fclose(f);
    if (c->n_protos == 0) { snprintf(err, err_cap, "no prototypes in %s", path); return false; }
    return true;
}

char pchie_visnav_px_class(const pchie_visnav_enc *c, int r, int g, int b) {
    long best = -1;
    char s = '?';
    for (int i = 0; i < c->n_protos; ++i) {
        const pchie_visnav_proto *p = &c->protos[i];
        const long d = (long)(r - p->r) * (r - p->r) + (long)(g - p->g) * (g - p->g) + (long)(b - p->b) * (b - p->b);
        if (best < 0 || d < best) { best = d; s = p->c; }
    }
    return s;
}
void pchie_visnav_dir_view_init(pchie_visnav_dir_view *v) {
    memset(v, 0, sizeof *v);
    for (int i = 0; i < 4; ++i) { v->cells[i] = PCHIE_VISNAV_UNKNOWN; v->band_cls[i] = '?'; }
}
void pchie_visnav_encode_dir(const pchie_visnav_enc *c, int w, int h, const uint8_t *rgb, pchie_visnav_dir_view *v) {
    pchie_visnav_dir_view_init(v);
    const double sx = (double)w / 320.0, sy = (double)h / 180.0;
    char raw[4];
    v->band_pct[0] = 0;
    for (int k = 1; k <= 4; ++k) {
        int cnt[7] = {0, 0, 0, 0, 0, 0, 0};
        static const char C[7] = {'F', 'W', 'P', 'L', 'G', 'S', '?'};
        const int y0 = (int)(c->band_top[k] * sy), y1 = (int)(c->band_bot[k] * sy);
        const int x0 = (int)((160 - c->strip_half) * sx), x1 = (int)((160 + c->strip_half) * sx);
        int tot = 0;
        const int yy0 = y0 > 0 ? y0 : 0, yy1 = y1 < h ? y1 : h;
        const int xx0 = x0 > 0 ? x0 : 0, xx1 = x1 < w ? x1 : w;
        for (int y = yy0; y < yy1; ++y)
            for (int x = xx0; x < xx1; ++x) {
                const uint8_t *q = &rgb[((size_t)y * (size_t)w + (size_t)x) * 3];
                const char pc = pchie_visnav_px_class(c, q[0], q[1], q[2]);
                int i = 6;
                for (int j = 0; j < 6; ++j) if (C[j] == pc) i = j;
                ++cnt[i];
                ++tot;
            }
        if (tot < 1) tot = 1;
        char vb = 'F';
        if (cnt[3] * 100 >= c->lamp_pct * tot && (!c->lamp_beats_glass || cnt[3] > cnt[4])) vb = 'L';
        else if (cnt[4] * 100 >= c->glass_pct * tot) vb = 'G';
        else if (cnt[2] * 100 >= c->pit_pct * tot) vb = 'P';
        else {
            int b = 0;
            for (int j = 1; j < 7; ++j) if (cnt[j] > cnt[b]) b = j;
            vb = C[b];
            if (vb == 'S' || vb == '?') vb = 'W';
        }
        raw[k - 1] = vb;
        v->band_cls[k - 1] = vb;
        char buf[96];
        snprintf(buf, sizeof buf, "%sb%d[F%d W%d P%d L%d G%d S%d]", k > 1 ? " " : "", k, cnt[0] * 100 / tot, cnt[1] * 100 / tot,
                 cnt[2] * 100 / tot, cnt[3] * 100 / tot, cnt[4] * 100 / tot, cnt[5] * 100 / tot);
        size_t used = strlen(v->band_pct);
        if (used + strlen(buf) < sizeof v->band_pct) memcpy(v->band_pct + used, buf, strlen(buf) + 1);
        for (int j = 0; j < 6; ++j) v->bpct[k - 1][j] = cnt[j] * 100 / tot;
    }
    for (int k = 0; k < 4; ++k) {
        const char b = raw[k];
        int cs = PCHIE_VISNAV_FLOOR;
        if (b == 'F') cs = PCHIE_VISNAV_FLOOR;
        else if (b == 'W') cs = PCHIE_VISNAV_WALL;
        else if (b == 'P') cs = PCHIE_VISNAV_PIT;
        else if (b == 'G') cs = PCHIE_VISNAV_DOOR;
        else if (b == 'L') cs = (k + 1 < 4) ? (raw[k + 1] == 'L' ? PCHIE_VISNAV_KEY : PCHIE_VISNAV_EXIT) : PCHIE_VISNAV_LAMP;
        v->cells[k] = cs;
        v->n = k + 1;
        if (cs != PCHIE_VISNAV_FLOOR) return;
    }
    v->open_beyond = true;
}
void pchie_visnav_dir_phrase(const pchie_visnav_dir_view *v, char *out, size_t cap) {
    out[0] = 0;
    for (int k = 0; k < v->n; ++k) {
        if (k) {
            size_t n = strlen(out);
            if (n + 3 < cap) { out[n] = ','; out[n + 1] = ' '; out[n + 2] = 0; }
        }
        strncat(out, pchie_visnav_seen_word[v->cells[k]], cap - strlen(out) - 1);
    }
    if (v->open_beyond) strncat(out, ", more", cap - strlen(out) - 1);
}

void pchie_visnav_in_init(pchie_visnav_in *in) {
    memset(in, 0, sizeof *in);
    for (int r = 0; r < 4; ++r) {
        in->cell1[r] = 7;
        in->occ[r] = 7;
        in->key_clean[r] = true;
    }
}
void pchie_visnav_out_init(pchie_visnav_out *o) {
    memset(o, 0, sizeof *o);
    o->take_r = o->open_r = -1;
    o->pol_top = o->blank_top = o->choice = -1;
}
void pchie_visnav_mem_word(int n, char *out, size_t cap) {
    if (n == 0) snprintf(out, cap, "new");
    else if (n == 1) snprintf(out, cap, "walked once");
    else snprintf(out, cap, "walked %d times", n);
}
void pchie_visnav_dir_tag(const pchie_visnav_in *in, int r, char *out, size_t cap) {
    if (in->shut[r]) snprintf(out, cap, "shut");
    else pchie_visnav_mem_word(in->nvis[r], out, cap);
}
void pchie_visnav_first_occluder(const pchie_visnav_dir_view *v, int *kind, int *at) {
    *kind = PCHIE_VISNAV_UNKNOWN;
    *at = 0;
    for (int k = 0; k < v->n; ++k)
        if (v->cells[k] != PCHIE_VISNAV_FLOOR) { *kind = v->cells[k]; *at = k + 1; return; }
}
bool pchie_visnav_glass_at_feet(const pchie_visnav_dir_view *v) {
    return v->bpct[0][3] >= 3 && v->bpct[0][4] >= 12 && v->bpct[0][0] < 70;
}
int pchie_visnav_occluder_world(const pchie_visnav_dir_view *v, int kind, int at) {
    if (at <= 0) return 0;
    if (kind == PCHIE_VISNAV_DOOR && at == 2 && pchie_visnav_glass_at_feet(v)) return 1;
    return at;
}
bool pchie_visnav_key_bands_clean(const pchie_visnav_dir_view *v, int at) {
    if (at <= 0) return false;
    const int last = at < 3 ? at : 3;
    for (int k = at - 1; k <= last; ++k)
        if (v->bpct[k][4] > 10) return false;
    return true;
}
static int append(char *dst, size_t cap, const char *s) {
    size_t n = strlen(dst), m = strlen(s);
    if (n + m + 1 > cap) return 0;
    memcpy(dst + n, s, m + 1);
    return 1;
}
void pchie_visnav_build_obs(const pchie_visnav_in *in, pchie_visnav_out *o) {
    o->obs[0] = o->blank[0] = o->leaf_log[0] = 0;
    pchie_visnav_out g;
    pchie_visnav_out_init(&g);
    if (in->reach > 0) pchie_visnav_gate(in, &g);
    for (int r = 0; r < 4; ++r) {
        const bool walk = in->cell1[r] == PCHIE_VISNAV_FLOOR || in->cell1[r] == PCHIE_VISNAV_EXIT;
        const char *rt = "";
        if (in->reach > 0 && walk) {
            if (g.take_r == r && in->occ[r] == PCHIE_VISNAV_KEY) rt = "; the key is within reach";
            else if (g.open_r == r && in->occ[r] == PCHIE_VISNAV_DOOR) rt = "; the door is within reach";
        }
        char tag[64];
        pchie_visnav_dir_tag(in, r, tag, sizeof tag);
        append(o->obs, sizeof o->obs, pchie_visnav_rel[r]);
        append(o->obs, sizeof o->obs, ": ");
        append(o->obs, sizeof o->obs, in->phrase[r]);
        if (walk || in->shut[r]) {
            append(o->obs, sizeof o->obs, " (");
            append(o->obs, sizeof o->obs, tag);
            append(o->obs, sizeof o->obs, rt);
            append(o->obs, sizeof o->obs, ")");
        }
        append(o->obs, sizeof o->obs, "\n");
        append(o->blank, sizeof o->blank, pchie_visnav_rel[r]);
        append(o->blank, sizeof o->blank, ": unknown (");
        append(o->blank, sizeof o->blank, tag);
        append(o->blank, sizeof o->blank, ")\n");
    }
    append(o->obs, sizeof o->obs, in->ascii);
    char tail[256];
    snprintf(tail, sizeof tail, "key carried: %s\nlast moves: %s", in->carrying ? "yes" : "no", in->recent);
    append(o->obs, sizeof o->obs, tail);
    append(o->blank, sizeof o->blank, tail);
}
void pchie_visnav_gate(const pchie_visnav_in *in, pchie_visnav_out *o) {
    for (int k = 0; k < PCHIE_VISNAV_N_ACT; ++k) o->allowed[k] = false;
    o->take_r = o->open_r = -1;
    o->take_w = o->open_w = 0;
    for (int r = 0; r < 4; ++r) {
        const int c1 = in->cell1[r];
        if (!in->shut[r]) {
            if (c1 == PCHIE_VISNAV_FLOOR || c1 == PCHIE_VISNAV_EXIT) o->allowed[r] = true;
            if (c1 == PCHIE_VISNAV_KEY && in->carrying) o->allowed[r] = true;
        }
        if (c1 == PCHIE_VISNAV_KEY && !in->carrying && o->take_r < 0) o->take_r = r;
        if (c1 == PCHIE_VISNAV_DOOR && in->carrying && o->open_r < 0) o->open_r = r;
        if (in->shut[r] && in->carrying && o->open_r < 0 && c1 == PCHIE_VISNAV_FLOOR && in->occ[r] == PCHIE_VISNAV_DOOR &&
            in->occ_at[r] == 2)
            o->open_r = r;
        if (o->take_r == r && o->take_w == 0) o->take_w = 1;
        if (o->open_r == r && o->open_w == 0) o->open_w = 1;
        if (in->reach > 0 && !in->reach_miss[r] && !(in->shut[r] && in->occ_at[r] >= 3)) {
            const int w = in->occ_world[r];
            if (w >= 1 && w <= in->reach) {
                if (in->occ[r] == PCHIE_VISNAV_KEY && !in->carrying && in->key_clean[r] && o->take_r < 0) {
                    o->take_r = r;
                    o->take_w = w;
                }
                if (in->occ[r] == PCHIE_VISNAV_DOOR && in->carrying && o->open_r < 0) {
                    o->open_r = r;
                    o->open_w = w;
                }
            }
        }
    }
    if (o->take_r >= 0) o->allowed[PCHIE_VISNAV_TAKE] = true;
    if (o->open_r >= 0) o->allowed[PCHIE_VISNAV_OPEN] = true;
    o->n_allowed = 0;
    for (int k = 0; k < PCHIE_VISNAV_N_ACT; ++k) o->n_allowed += o->allowed[k];
    if (o->n_allowed == 0) {
        for (int k = 0; k < 4; ++k)
            if (!in->shut[k]) { o->allowed[k] = true; ++o->n_allowed; }
    }
    if (o->n_allowed == 0) {
        for (int k = 0; k < 4; ++k) o->allowed[k] = true;
        o->n_allowed = 4;
    }
}
void pchie_visnav_reach_fields(const pchie_visnav_dir_view *v, pchie_visnav_in *in, int r) {
    in->occ_world[r] = pchie_visnav_occluder_world(v, in->occ[r], in->occ_at[r]);
    in->key_clean[r] = in->occ[r] == PCHIE_VISNAV_KEY ? pchie_visnav_key_bands_clean(v, in->occ_at[r]) : true;
}

void pchie_visnav_shut_init(pchie_visnav_shut *m) { m->n = 0; }
static int shut_find(const pchie_visnav_shut *m, int x, int y, int d) {
    for (int i = 0; i < m->n; ++i)
        if (m->x[i] == x && m->y[i] == y && m->d[i] == d) return i;
    return -1;
}
void pchie_visnav_shut_mark(pchie_visnav_shut *m, int x, int y, int d) {
    if (shut_find(m, x, y, d) >= 0) return;
    if (m->n >= PCHIE_VISNAV_SHUT_CAP) return;
    m->x[m->n] = x;
    m->y[m->n] = y;
    m->d[m->n] = d;
    ++m->n;
}
void pchie_visnav_shut_clear(pchie_visnav_shut *m, int x, int y, int d) {
    const int i = shut_find(m, x, y, d);
    if (i < 0) return;
    m->x[i] = m->x[m->n - 1];
    m->y[i] = m->y[m->n - 1];
    m->d[i] = m->d[m->n - 1];
    --m->n;
}
bool pchie_visnav_shut_is(const pchie_visnav_shut *m, int x, int y, int d) { return shut_find(m, x, y, d) >= 0; }
