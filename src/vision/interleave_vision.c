/* Bolt PCHIE (C port) - interleaving vision sampler. See interleave_vision.h for the design.
 *
 * How a field is read: the image is tiled by a center-out quadtree whose block size is
 * capped by the foveation ceiling of the radius band nearest the block (dense 1x1 reading
 * at the center, coarse blocks at the periphery). The blocks are then ordered by a
 * center-first visit order (the spiral rings, or JD's center-out serpentine) and dealt
 * alternately to the left and right streams: the left spiral reads a block, leaves the
 * next in between, the right spiral reads that one. Neither stream tiles the field alone;
 * together they tile it exactly once.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/interleave_vision.h"
#include "pchie_c/sha256.h"
#include <stdlib.h>
#include <string.h>

void pchie_iv_params_defaults(pchie_iv_params *p, int width, int height) {
    memset(p, 0, sizeof *p);
    p->width = width;
    p->height = height;
    p->mode = PCHIE_IV_SPIRAL;
    p->base_group = 1;
    p->fovea_step = 1;
    p->band_radius = 8;
}

void pchie_iv_stream_init(pchie_iv_stream *s, int side) {
    memset(s, 0, sizeof *s);
    s->side = side;
}

void pchie_iv_stream_free(pchie_iv_stream *s) {
    free(s->items);
    s->items = NULL;
    s->n = s->cap = 0;
}

static bool stream_push(pchie_iv_stream *s, const pchie_iv_sample *v) {
    if (s->n == s->cap) {
        const size_t cap = s->cap ? s->cap * 2 : 64;
        pchie_iv_sample *items = realloc(s->items, cap * sizeof *items);
        if (!items) return false;
        s->items = items;
        s->cap = cap;
    }
    s->items[s->n++] = *v;
    return true;
}

int pchie_iv_band_of(const pchie_iv_params *p, int x, int y) {
    const int cx = p->width / 2, cy = p->height / 2;
    int dx = x - cx, dy = y - cy;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    const int d = dx > dy ? dx : dy; /* Chebyshev distance from the center pixel */
    return d / p->band_radius;
}

int pchie_iv_group_for_band(const pchie_iv_params *p, int band) {
    return p->base_group + band * p->fovea_step;
}

void pchie_iv_group_extent(const pchie_iv_params *p, const pchie_iv_sample *s, int *x0, int *y0, int *x1, int *y1) {
    *x0 = s->x;
    *y0 = s->y;
    *x1 = s->x + s->group < p->width ? s->x + s->group : p->width;
    *y1 = s->y + s->group < p->height ? s->y + s->group : p->height;
}

/* Append pixel (x, y) to the visit sequence if it lies inside the image. */
static bool seq_push(uint32_t **seq, size_t *n, size_t *cap, const pchie_iv_params *p, int x, int y) {
    if (x < 0 || y < 0 || x >= p->width || y >= p->height) return true;
    if (*n == *cap) {
        const size_t ncap = *cap ? *cap * 2 : 256;
        uint32_t *grown = realloc(*seq, ncap * sizeof *grown);
        if (!grown) return false;
        *seq = grown;
        *cap = ncap;
    }
    (*seq)[(*n)++] = (uint32_t)y * (uint32_t)p->width + (uint32_t)x;
    return true;
}

/* Spiral visit order: Chebyshev rings around the center pixel, ring 0 first; each ring is
 * walked clockwise starting at its top-left corner. Center first, periphery last. */
static bool seq_spiral(const pchie_iv_params *p, uint32_t **seq, size_t *n, size_t *cap) {
    const int cx = p->width / 2, cy = p->height / 2;
    int r_max = cx > cy ? cx : cy;
    const int rx = p->width - 1 - cx, ry = p->height - 1 - cy;
    if (rx > r_max) r_max = rx;
    if (ry > r_max) r_max = ry;
    for (int r = 0; r <= r_max; ++r) {
        if (r == 0) {
            if (!seq_push(seq, n, cap, p, cx, cy)) return false;
            continue;
        }
        for (int x = cx - r; x <= cx + r; ++x) /* top edge, left to right */
            if (!seq_push(seq, n, cap, p, x, cy - r)) return false;
        for (int y = cy - r + 1; y <= cy + r; ++y) /* right edge, top to bottom */
            if (!seq_push(seq, n, cap, p, cx + r, y)) return false;
        for (int x = cx + r - 1; x >= cx - r; --x) /* bottom edge, right to left */
            if (!seq_push(seq, n, cap, p, x, cy + r)) return false;
        for (int y = cy + r - 1; y >= cy - r + 1; --y) /* left edge, bottom to top */
            if (!seq_push(seq, n, cap, p, cx - r, y)) return false;
    }
    return true;
}

/* Serpentine visit order (JD's second variant): rows expand from the center row upward to
 * the top and downward to the bottom, alternating (center, up 1, down 1, up 2, down 2, ...);
 * each row is swept in the opposite direction from the row before it. */
static bool seq_serpentine(const pchie_iv_params *p, uint32_t **seq, size_t *n, size_t *cap) {
    const int cy = p->height / 2;
    size_t row_no = 0;
    for (int d = 0;; ++d) {
        int rows[2];
        int nrows = 0;
        if (d == 0) {
            rows[nrows++] = cy;
        } else {
            if (cy - d >= 0) rows[nrows++] = cy - d;        /* upward first */
            if (cy + d < p->height) rows[nrows++] = cy + d; /* then mirrored downward */
        }
        if (nrows == 0) break;
        for (int i = 0; i < nrows; ++i, ++row_no) {
            const int y = rows[i];
            if (row_no % 2 == 0) {
                for (int x = 0; x < p->width; ++x)
                    if (!seq_push(seq, n, cap, p, x, y)) return false;
            } else {
                for (int x = p->width - 1; x >= 0; --x)
                    if (!seq_push(seq, n, cap, p, x, y)) return false;
            }
        }
    }
    return true;
}

/* One quadtree leaf: a square block of the tiling, keyed by the earliest visit-order
 * position of any of its pixels (its innermost ground is read first). */
typedef struct {
    int x, y, size;
    uint32_t key;
} iv_leaf;

static bool leaf_push(iv_leaf **arr, size_t *n, size_t *cap, int x, int y, int size, uint32_t key) {
    if (*n == *cap) {
        const size_t ncap = *cap ? *cap * 2 : 256;
        iv_leaf *grown = realloc(*arr, ncap * sizeof *grown);
        if (!grown) return false;
        *arr = grown;
        *cap = ncap;
    }
    (*arr)[*n] = (iv_leaf){x, y, size, key};
    ++*n;
    return true;
}

/* Recursively tile the square (x, y, size): subdivide while the block is coarser than the
 * foveation ceiling of the radius band at the block's nearest point to the center, so no
 * pixel is ever read more coarsely than its own band allows. Leaves partition the image
 * exactly; blocks are clipped to the image for distance and key purposes only. */
static bool collect(const pchie_iv_params *p, const uint32_t *order, int x, int y, int size, iv_leaf **arr,
                    size_t *n, size_t *cap) {
    const int ix0 = x < 0 ? 0 : x, iy0 = y < 0 ? 0 : y;
    const int ix1 = x + size > p->width ? p->width : x + size;
    const int iy1 = y + size > p->height ? p->height : y + size;
    if (ix0 >= ix1 || iy0 >= iy1) return true; /* no image ground in this square */
    if (size > 1) {
        const int cx = p->width / 2, cy = p->height / 2;
        const int dx = cx < ix0 ? ix0 - cx : (cx > ix1 - 1 ? cx - (ix1 - 1) : 0);
        const int dy = cy < iy0 ? iy0 - cy : (cy > iy1 - 1 ? cy - (iy1 - 1) : 0);
        const int dmin = dx > dy ? dx : dy;
        const int ceiling = pchie_iv_group_for_band(p, dmin / p->band_radius);
        if (size > ceiling) {
            const int h = size / 2;
            return collect(p, order, x, y, h, arr, n, cap) && collect(p, order, x + h, y, h, arr, n, cap) &&
                   collect(p, order, x, y + h, h, arr, n, cap) && collect(p, order, x + h, y + h, h, arr, n, cap);
        }
    }
    uint32_t key = UINT32_MAX;
    for (int yy = iy0; yy < iy1; ++yy)
        for (int xx = ix0; xx < ix1; ++xx) {
            const uint32_t o = order[(size_t)yy * (size_t)p->width + (size_t)xx];
            if (o < key) key = o;
        }
    return leaf_push(arr, n, cap, x, y, size, key);
}

static int leaf_cmp(const void *a, const void *b) {
    const iv_leaf *la = a, *lb = b;
    if (la->key != lb->key) return la->key < lb->key ? -1 : 1;
    if (la->y != lb->y) return la->y < lb->y ? -1 : 1;
    if (la->x != lb->x) return la->x < lb->x ? -1 : 1;
    return 0;
}

bool pchie_iv_generate(const pchie_iv_params *p, pchie_iv_stream *left, pchie_iv_stream *right, pchie_err *err) {
    /* Dimension caps keep every stored quantity inside its field: sample group and band
     * are uint16_t, and the visit-order index is uint32_t. 32768 per side keeps the
     * quadtree root (and so every group) at or under 32768, the largest band at or
     * under 16384, and the pixel count at 2^30. Far beyond any camera frame; the caps
     * exist so absurd params fail cleanly instead of truncating silently. */
    if (!p || p->width < 1 || p->height < 1 || p->width > 32768 || p->height > 32768 || p->base_group < 1 ||
        p->fovea_step < 0 || p->band_radius < 1 ||
        (p->mode != PCHIE_IV_SPIRAL && p->mode != PCHIE_IV_SERPENTINE)) {
        if (err) pchie_err_set(err, "interleave_vision: bad params (width/height in 1..32768, base_group/band_radius >= 1, fovea_step >= 0)");
        return false;
    }
    left->n = 0;
    right->n = 0;
    left->side = PCHIE_IV_LEFT;
    right->side = PCHIE_IV_RIGHT;

    const size_t npix = (size_t)p->width * (size_t)p->height;
    uint32_t *seq = NULL, *order = malloc(npix * sizeof *order);
    iv_leaf *leaves = NULL;
    size_t nseq = 0, capseq = 0, nleaves = 0, capleaves = 0;
    bool ok = order != NULL;
    if (ok) ok = p->mode == PCHIE_IV_SPIRAL ? seq_spiral(p, &seq, &nseq, &capseq) : seq_serpentine(p, &seq, &nseq, &capseq);
    if (ok && nseq != npix) ok = false; /* both visit orders cover every pixel exactly once */
    if (ok)
        for (size_t i = 0; i < nseq; ++i) order[seq[i]] = (uint32_t)i;

    int root = 1;
    const int m = p->width > p->height ? p->width : p->height;
    while (root < m) root *= 2;
    if (ok) ok = collect(p, order, 0, 0, root, &leaves, &nleaves, &capleaves);
    if (ok && nleaves > 1) qsort(leaves, nleaves, sizeof *leaves, leaf_cmp);

    /* Deal the ordered blocks alternately: left reads one, leaves the next in between,
     * right reads that one. Neither stream alone covers the field (JD's invariant). */
    for (size_t i = 0; ok && i < nleaves; ++i) {
        const iv_leaf *lf = &leaves[i];
        const pchie_iv_sample s = {lf->x, lf->y, (uint16_t)lf->size,
                                   (uint16_t)pchie_iv_band_of(p, lf->x, lf->y)};
        ok = stream_push(i % 2 == 0 ? left : right, &s);
    }
    free(leaves);
    free(seq);
    free(order);
    if (!ok && err) pchie_err_set(err, "interleave_vision: generation failed (out of memory or incomplete visit order)");
    return ok;
}

void pchie_iv_stream_digest(const pchie_iv_stream *s, uint8_t out[32]) {
    pchie_buf b;
    pchie_buf_init(&b);
    const uint8_t side = (uint8_t)s->side;
    pchie_buf_append(&b, &side, 1);
    uint8_t tmp[8];
    for (int i = 0; i < 8; ++i) tmp[i] = (uint8_t)((uint64_t)s->n >> (56 - 8 * i));
    pchie_buf_append(&b, tmp, 8);
    for (size_t i = 0; i < s->n; ++i) {
        const pchie_iv_sample *v = &s->items[i];
        const uint32_t fields[2] = {(uint32_t)v->x, (uint32_t)v->y};
        for (int f = 0; f < 2; ++f)
            for (int k = 0; k < 4; ++k) {
                const uint8_t byte = (uint8_t)(fields[f] >> (24 - 8 * k));
                pchie_buf_append(&b, &byte, 1);
            }
        const uint16_t halfs[2] = {v->group, v->band};
        for (int f = 0; f < 2; ++f)
            for (int k = 0; k < 2; ++k) {
                const uint8_t byte = (uint8_t)(halfs[f] >> (8 - 8 * k));
                pchie_buf_append(&b, &byte, 1);
            }
    }
    pchie_sha256(b.data, b.len, out);
    pchie_buf_free(&b);
}
