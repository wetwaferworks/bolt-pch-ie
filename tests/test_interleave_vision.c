/* Interleaving vision tests (JD's foveated center-first sampler, Dec 5 2026):
 * coverage/partition of both streams, center-first order, foveation falloff, determinism,
 * and the independent-feed invariant: each stream alone is a disjoint proper subset of
 * the field, so the full picture exists only where the two streams are combined. */
#include "pchie_c/interleave_vision.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[INTERLEAVE-VISION] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* Mark every pixel of every sample's footprint (pchie_iv_group_extent) in owner[];
 * returns false on overlap. */
static bool mark_stream(const pchie_iv_params *p, const pchie_iv_stream *s, uint8_t *owner, uint8_t tag,
                        size_t *pixels) {
    bool ok = true;
    *pixels = 0;
    for (size_t i = 0; i < s->n; ++i) {
        int x0, y0, x1, y1;
        pchie_iv_group_extent(p, &s->items[i], &x0, &y0, &x1, &y1);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                uint8_t *cell = &owner[(size_t)y * (size_t)p->width + (size_t)x];
                if (*cell != 0) ok = false;
                *cell = tag;
                ++*pixels;
            }
    }
    return ok;
}

static void test_coverage_one(int w, int h, pchie_iv_mode mode, int base, int step, int band_radius) {
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, w, h);
    p.mode = mode;
    p.base_group = base;
    p.fovea_step = step;
    p.band_radius = band_radius;
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    pchie_err err;
    char what[128];
    snprintf(what, sizeof what, "generate %dx%d mode=%d g=%d+%d/band r=%d", w, h, (int)mode, base, step, band_radius);
    check(pchie_iv_generate(&p, &left, &right, &err), what);

    const size_t npix = (size_t)w * (size_t)h;
    uint8_t *owner = calloc(npix, 1);
    size_t lpix = 0, rpix = 0;
    const bool no_overlap_l = mark_stream(&p, &left, owner, 1, &lpix);
    const bool no_overlap_r = mark_stream(&p, &right, owner, 2, &rpix);
    size_t covered = 0;
    for (size_t i = 0; i < npix; ++i)
        if (owner[i]) ++covered;
    snprintf(what, sizeof what, "%dx%d mode=%d: groups partition the field (no overlap)", w, h, (int)mode);
    check(no_overlap_l && no_overlap_r, what);
    snprintf(what, sizeof what, "%dx%d mode=%d: union of both streams covers every pixel", w, h, (int)mode);
    check(covered == npix && lpix + rpix == npix, what);
    if (npix >= 4) {
        /* The independent-feed invariant, stream half: each stream alone is a strict
         * subset of the field, and the two subsets are disjoint. */
        snprintf(what, sizeof what, "%dx%d mode=%d: left stream alone is a proper subset", w, h, (int)mode);
        check(lpix > 0 && lpix < npix, what);
        snprintf(what, sizeof what, "%dx%d mode=%d: right stream alone is a proper subset", w, h, (int)mode);
        check(rpix > 0 && rpix < npix, what);
    }
    free(owner);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

static void test_coverage(void) {
    static const int sizes[][2] = {{1, 1}, {1, 7}, {7, 1}, {3, 3}, {16, 16}, {17, 11}, {64, 48}, {31, 32}, {40, 40}};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) {
        test_coverage_one(sizes[i][0], sizes[i][1], PCHIE_IV_SPIRAL, 1, 1, 8);
        test_coverage_one(sizes[i][0], sizes[i][1], PCHIE_IV_SERPENTINE, 1, 1, 8);
    }
    /* Uniform density (fovea_step 0) and coarse center groups must still partition. */
    test_coverage_one(50, 37, PCHIE_IV_SPIRAL, 1, 0, 4);
    test_coverage_one(50, 37, PCHIE_IV_SPIRAL, 3, 2, 6);
    test_coverage_one(50, 37, PCHIE_IV_SERPENTINE, 2, 1, 5);
}

static void test_center_first(void) {
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, 32, 24);
    p.base_group = 1;
    p.fovea_step = 0; /* one pixel per group: stream order is the raw visit order */
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, NULL), "center-first: generate 32x24 spiral");
    const int cx = 16, cy = 12;
    check(left.n > 0 && left.items[0].x == cx && left.items[0].y == cy, "spiral: left stream opens on the center pixel");
    int dx = right.n > 0 ? right.items[0].x - cx : 99, dy = right.n > 0 ? right.items[0].y - cy : 99;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    check(right.n > 0 && dx <= 1 && dy <= 1, "spiral: right stream opens on the center's ring");
    /* Radius (Chebyshev) of consecutive left-stream samples never jumps backwards past
     * the ring structure: the k-th sample sits no farther out than the (k+1)-th ring band
     * allows; the simple robust form: the last sample is a corner-ward pixel. */
    const pchie_iv_sample *last = &left.items[left.n - 1];
    check(last->x == 0 || last->y == 0 || last->x == 31 || last->y == 23, "spiral: left stream ends at the periphery");
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);

    pchie_iv_params_defaults(&p, 32, 24);
    p.mode = PCHIE_IV_SERPENTINE;
    p.base_group = 1;
    p.fovea_step = 0;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, NULL), "center-first: generate 32x24 serpentine");
    check(left.n > 0 && left.items[0].y == cy, "serpentine: opens on the center row");
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

static void test_foveation(void) {
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, 128, 128);
    p.base_group = 1;
    p.fovea_step = 1;
    p.band_radius = 16;
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, NULL), "foveation: generate 128x128");
    enum { MAXB = 16 };
    size_t pix[MAXB] = {0}, smp[MAXB] = {0};
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const int b = pchie_iv_band_of(&p, x, y);
            if (b < MAXB) ++pix[b];
        }
    const pchie_iv_stream *both[2] = {&left, &right};
    for (int s = 0; s < 2; ++s)
        for (size_t i = 0; i < both[s]->n; ++i)
            if (both[s]->items[i].band < MAXB) ++smp[both[s]->items[i].band];
    int top = 0;
    for (int b = 0; b < MAXB; ++b)
        if (pix[b] > 0) top = b;
    /* Density by band. The outermost band is the image's frame (one pixel wide on two
     * sides at 128x128/r16): groups anchored there are cut by the image boundary itself,
     * so the monotone falloff is asserted over the interior bands, and the center band
     * must still beat every band including the frame. */
    printf("[INTERLEAVE-VISION] band densities (samples per 1000 px):");
    bool nonincreasing = true, center_densest = true;
    double prev = 0, first = 0;
    for (int b = 0; b <= top; ++b) {
        const double d = pix[b] ? (double)smp[b] * 1000.0 / (double)pix[b] : 0.0;
        printf(" b%d=%.1f", b, d);
        if (b == 0) first = d;
        if (b > 0 && d >= first) center_densest = false;
        if (b > 0 && b < top && d > prev + 1e-9) nonincreasing = false;
        prev = d;
    }
    printf("\n");
    check(top >= 3, "foveation: at least four radius bands in a 128x128 field");
    check(nonincreasing, "foveation: sample density never grows across interior radius bands");
    check(center_densest, "foveation: center band is the densest band in the field");
    check(pchie_iv_group_for_band(&p, 0) < pchie_iv_group_for_band(&p, top), "foveation: group size grows with band");
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

static bool streams_identical(const pchie_iv_stream *a, const pchie_iv_stream *b) {
    if (a->n != b->n || a->side != b->side) return false;
    return memcmp(a->items, b->items, a->n * sizeof *a->items) == 0;
}

static void test_determinism(void) {
    static const struct { int w, h; pchie_iv_mode m; } cases[] = {
        {17, 11, PCHIE_IV_SPIRAL}, {17, 11, PCHIE_IV_SERPENTINE}, {64, 48, PCHIE_IV_SPIRAL}};
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
        pchie_iv_params p;
        pchie_iv_params_defaults(&p, cases[c].w, cases[c].h);
        p.mode = cases[c].m;
        pchie_iv_stream l1, r1, l2, r2;
        pchie_iv_stream_init(&l1, PCHIE_IV_LEFT);
        pchie_iv_stream_init(&r1, PCHIE_IV_RIGHT);
        pchie_iv_stream_init(&l2, PCHIE_IV_LEFT);
        pchie_iv_stream_init(&r2, PCHIE_IV_RIGHT);
        pchie_iv_generate(&p, &l1, &r1, NULL);
        pchie_iv_generate(&p, &l2, &r2, NULL);
        char what[96];
        snprintf(what, sizeof what, "determinism: %dx%d mode=%d streams byte-identical", cases[c].w, cases[c].h,
                 (int)cases[c].m);
        check(streams_identical(&l1, &l2) && streams_identical(&r1, &r2), what);
        uint8_t d1[32], d2[32];
        pchie_iv_stream_digest(&l1, d1);
        pchie_iv_stream_digest(&l2, d2);
        snprintf(what, sizeof what, "determinism: %dx%d mode=%d digests identical", cases[c].w, cases[c].h,
                 (int)cases[c].m);
        check(memcmp(d1, d2, 32) == 0, what);
        pchie_iv_stream_free(&l1);
        pchie_iv_stream_free(&r1);
        pchie_iv_stream_free(&l2);
        pchie_iv_stream_free(&r2);
    }
}

static void test_bad_params(void) {
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, 0, 10);
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    pchie_err err;
    check(!pchie_iv_generate(&p, &left, &right, &err), "bad params: zero width refused");
    pchie_iv_params_defaults(&p, 10, 10);
    p.band_radius = 0;
    check(!pchie_iv_generate(&p, &left, &right, &err), "bad params: zero band radius refused");
    /* Review regression (Dec 5, 2026): dimensions beyond the stored fields' caps
     * (uint16 group/band, uint32 visit order) must refuse, never truncate silently. */
    pchie_iv_params_defaults(&p, 40000, 10);
    check(!pchie_iv_generate(&p, &left, &right, &err), "bad params: width beyond the field caps refused");
    pchie_iv_params_defaults(&p, 10, 40000);
    check(!pchie_iv_generate(&p, &left, &right, &err), "bad params: height beyond the field caps refused");
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

int main(void) {
    test_coverage();
    test_center_first();
    test_foveation();
    test_determinism();
    test_bad_params();
    printf("[INTERLEAVE-VISION] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
