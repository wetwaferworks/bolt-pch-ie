/* Model metacognate feeding system tests (JD's penultimate PCHIE structure, Dec 5 2026).
 * Deterministic stub interpreters and a stub metacognate prove the full query loop end to
 * end, and the independent-feed invariant: each hemisphere is fed ONLY its own spiral
 * stream through its own opaque port; each reading alone covers a proper subset of the
 * field; the full picture is reconstructed only at the metacognate, where both readings
 * meet. Journal (harness hash chain) heads must be identical across repeated runs. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/metacognate.h"
#include "pchie_c/sha256.h"
#include "nq2_test_pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[METACOGNATE] %-72s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}

/* ---- stub hemisphere interpreter: deterministic, instrumented for the invariant ---- */
typedef struct {
    int expect_side;
    int swaps;
    const pchie_iv_stream *seen_stream; /* the only stream this stub was ever handed */
    int seen_side;
    size_t seen_count;
    char label[16];
    /* reconstruction scenario: the test image and this side's per-sample means */
    const uint8_t *image;
    int img_w, img_h;
    double *aggs;
    size_t n_aggs;
    /* pillar sampling: exactly what the metacognate handed this hemisphere */
    int sample_calls;
    int sampled_pillar;
    size_t sampled_len;
    uint8_t sample_digest[32];
} stub_interp;

static bool stub_swap(void *self, pchie_err *err) {
    (void)err;
    ++((stub_interp *)self)->swaps;
    return true;
}
static bool stub_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    stub_interp *st = self;
    (void)err;
    /* The port is the stub's whole world: record exactly what it could reach. */
    st->seen_side = pchie_rec_feed_side(feed);
    st->seen_stream = pchie_rec_feed_stream(feed);
    st->seen_count = pchie_rec_feed_count(feed);
    if (st->image) {
        /* Reconstruction scenario: interpret each sample as the mean of its footprint,
         * the aggregate a real interpreter would hand up for its subset. */
        const pchie_iv_stream *stream = pchie_rec_feed_stream(feed);
        free(st->aggs);
        st->aggs = malloc(stream->n * sizeof *st->aggs);
        st->n_aggs = stream->n;
        if (!st->aggs) return false;
        pchie_iv_params geom;
        pchie_iv_params_defaults(&geom, st->img_w, st->img_h);
        for (size_t i = 0; i < stream->n; ++i) {
            int x0, y0, x1, y1;
            pchie_iv_group_extent(&geom, &stream->items[i], &x0, &y0, &x1, &y1);
            double sum = 0;
            size_t cnt = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    sum += st->image[(size_t)y * (size_t)st->img_w + (size_t)x];
                    ++cnt;
                }
            st->aggs[i] = cnt ? sum / (double)cnt : 0.0;
        }
    }
    char text[64];
    snprintf(text, sizeof text, "reading-%s-%zu", st->label, st->seen_count);
    return pchie_rec_reading_from_feed(out, feed, text);
}
static bool stub_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                                  pchie_err *err) {
    stub_interp *st = self;
    (void)err;
    /* Record exactly what crossed: the sample bytes, never the pillar. */
    ++st->sample_calls;
    st->sampled_pillar = pillar;
    st->sampled_len = len;
    pchie_sha256(sample, len, st->sample_digest);
    pchie_rec_reading_free(out);
    pchie_rec_reading_init(out);
    /* The stub's understanding of the same pillar is a function of its swap state: the
     * swap ran just before this call, so a re-sample after a swap reads differently.
     * That is the property JD's access law is about, in miniature. */
    if (!pchie_buf_printf(&out->text, "pillar-%d-understood-by-%s-after-%d-swaps", pillar, st->label, st->swaps))
        return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}
static const char *stub_name(const void *self) { return ((const stub_interp *)self)->label; }
static void stub_destroy(void *self) {
    stub_interp *st = self;
    free(st->aggs);
    free(st);
}
static const pchie_rec_interp_ops stub_interp_ops = {stub_swap, stub_interpret, stub_interpret_sample, stub_name,
                                                     stub_destroy, NULL /* no directed pack loads */};

static pchie_rec_interpreter make_interp(int side, const char *label) {
    stub_interp *st = calloc(1, sizeof *st);
    st->expect_side = side;
    st->seen_side = -1;
    snprintf(st->label, sizeof st->label, "%s", label);
    pchie_rec_interpreter it = {&stub_interp_ops, st};
    return it;
}

/* ---- stub metacognate: composes the answer, and reconstructs the picture ---- */
typedef struct {
    pchie_iv_params geom; /* image geometry, for group footprints */
    int composes;
    size_t left_px, right_px, union_px;
    bool overlap;
    /* reconstruction scenario: the test image, the interp stubs holding the per-sample
     * aggregates, and the measured foveated signature */
    const uint8_t *image;
    const stub_interp *agg_left, *agg_right;
    double center_err, periph_err;
    size_t holes_left, holes_right; /* pixels one side alone leaves unreconstructed */
} stub_meta;

static size_t mark_reading(const stub_meta *sr, const pchie_rec_reading *r, uint8_t *owner, uint8_t tag,
                           bool *overlap) {
    size_t px = 0;
    for (size_t i = 0; i < r->n_samples; ++i) {
        int x0, y0, x1, y1;
        pchie_iv_group_extent(&sr->geom, &r->samples[i], &x0, &y0, &x1, &y1);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                uint8_t *cell = &owner[(size_t)y * (size_t)sr->geom.width + (size_t)x];
                if (*cell != 0 && *cell != tag) *overlap = true;
                *cell = tag;
                ++px;
            }
    }
    return px;
}
static bool stub_compose(void *self, const char *query, const pchie_rec_reading *left, const pchie_rec_reading *right,
                         pchie_buf *answer, pchie_err *err) {
    stub_meta *sr = self;
    (void)err;
    ++sr->composes;
    /* The full picture is reconstructed HERE, from the two readings, nowhere else. */
    uint8_t *owner = calloc((size_t)sr->geom.width * (size_t)sr->geom.height, 1);
    if (!owner) return false;
    sr->overlap = false;
    sr->left_px = mark_reading(sr, left, owner, 1, &sr->overlap);
    sr->right_px = mark_reading(sr, right, owner, 2, &sr->overlap);
    sr->union_px = 0;
    for (size_t i = 0; i < (size_t)sr->geom.width * (size_t)sr->geom.height; ++i)
        if (owner[i]) ++sr->union_px;
    free(owner);
    return pchie_buf_printf(answer, "Q=%s|L=%.*s|R=%.*s", query, (int)left->text.len, (const char *)left->text.data,
                            (int)right->text.len, (const char *)right->text.data);
}
static const char *stub_meta_name(const void *self) {
    (void)self;
    return "stub-metacognate";
}
static void stub_meta_destroy(void *self) { free(self); }
static const pchie_metacognate_ops stub_meta_ops = {stub_compose, stub_meta_name, stub_meta_destroy};

/* ---- reconstruction compose: rebuild the seen image from both readings' aggregates,
 * here at the metacognate and nowhere else, and measure the foveated signature ---- */
static void fill_reading(const stub_meta *sr, const pchie_rec_reading *r, const double *aggs, double *img,
                         uint8_t *covered) {
    for (size_t i = 0; i < r->n_samples; ++i) {
        int x0, y0, x1, y1;
        pchie_iv_group_extent(&sr->geom, &r->samples[i], &x0, &y0, &x1, &y1);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                img[(size_t)y * (size_t)sr->geom.width + (size_t)x] = aggs[i];
                covered[(size_t)y * (size_t)sr->geom.width + (size_t)x] = 1;
            }
    }
}
static bool stub_compose_recon(void *self, const char *query, const pchie_rec_reading *left,
                               const pchie_rec_reading *right, pchie_buf *answer, pchie_err *err) {
    stub_meta *sr = self;
    (void)err;
    ++sr->composes;
    const int w = sr->geom.width, h = sr->geom.height;
    const size_t npix = (size_t)w * (size_t)h;
    double *img = calloc(npix, sizeof *img);
    uint8_t *cov_l = calloc(npix, 1), *cov_r = calloc(npix, 1);
    if (!img || !cov_l || !cov_r) {
        free(img);
        free(cov_l);
        free(cov_r);
        return false;
    }
    fill_reading(sr, left, sr->agg_left->aggs, img, cov_l);
    fill_reading(sr, right, sr->agg_right->aggs, img, cov_r);
    sr->holes_left = sr->holes_right = 0;
    for (size_t i = 0; i < npix; ++i) {
        if (!cov_l[i]) ++sr->holes_left;
        if (!cov_r[i]) ++sr->holes_right;
    }
    /* Mean absolute error by region: the fovea (band 0) against the far periphery. */
    const int cx = w / 2, cy = h / 2;
    double ec = 0, ep = 0;
    size_t nc = 0, np = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int dx = x - cx, dy = y - cy;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            const int d = dx > dy ? dx : dy;
            const double e = img[(size_t)y * (size_t)w + (size_t)x] - sr->image[(size_t)y * (size_t)w + (size_t)x];
            const double ae = e < 0 ? -e : e;
            if (d <= sr->geom.band_radius) {
                ec += ae;
                ++nc;
            } else if (d >= 3 * sr->geom.band_radius) {
                ep += ae;
                ++np;
            }
        }
    sr->center_err = nc ? ec / (double)nc : 0.0;
    sr->periph_err = np ? ep / (double)np : 0.0;
    free(img);
    free(cov_l);
    free(cov_r);
    return pchie_buf_printf(answer, "recon Q=%s center=%.3f periph=%.3f", query, sr->center_err, sr->periph_err);
}
static const pchie_metacognate_ops stub_meta_recon_ops = {stub_compose_recon, stub_meta_name, stub_meta_destroy};

#define SWITCH_PACK "metacognate-switch-u8.nq2"
#define SWITCH_BAD_PACK "metacognate-switch-damaged-u8.nq2"
#define REUSE_PACK "metacognate-reuse-u8.nq2"
#define IMG_W 24
#define IMG_H 18

typedef struct {
    pchie_metacognate_system sys;
    pchie_iv_stream left, right;
    stub_interp *li, *ri;
    stub_meta *sr;
} scenario;

static bool scenario_build(scenario *sc, pchie_err *err) {
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, IMG_W, IMG_H);
    p.band_radius = 4;
    pchie_iv_stream_init(&sc->left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&sc->right, PCHIE_IV_RIGHT);
    if (!pchie_iv_generate(&p, &sc->left, &sc->right, err)) return false;
    pchie_rec_interpreter li = make_interp(PCHIE_IV_LEFT, "left");
    pchie_rec_interpreter ri = make_interp(PCHIE_IV_RIGHT, "right");
    sc->li = li.self;
    sc->ri = ri.self;
    sc->sr = calloc(1, sizeof *sc->sr);
    pchie_iv_params_defaults(&sc->sr->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sc->sr};
    return pchie_metacognate_system_init(&sc->sys, li, ri, rec, err);
}

static void scenario_free(scenario *sc) {
    pchie_metacognate_system_destroy(&sc->sys);
    pchie_iv_stream_free(&sc->left);
    pchie_iv_stream_free(&sc->right);
}

static void run_full_scenario(scenario *sc, pchie_buf *answer) {
    pchie_err err;
    check(pchie_metacognate_system_feed_vision(&sc->sys, &sc->left, &sc->right, &err), "scenario: vision feed accepted");
    static const uint8_t tensor_bytes[] = {1, 2, 3, 4, 5, 6, 7, 8};
    check(pchie_metacognate_system_feed_tensor(&sc->sys, "nanotensor", tensor_bytes, sizeof tensor_bytes, &err),
          "scenario: NanoTensor feed accepted");
    check(pchie_metacognate_system_answer(&sc->sys, "where is the key?", answer, &err), "scenario: query answered");
}

static void test_query_loop(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "init: system builds with stub models");

    pchie_buf answer;
    pchie_buf_init(&answer);
    check(!pchie_metacognate_system_answer(&sc.sys, "too early?", &answer, &err), "flow: answer before any feed is refused");
    check(!pchie_metacognate_system_feed_vision(&sc.sys, &sc.right, &sc.left, &err),
          "invariant: crossed streams are refused (left slot takes only the left stream)");

    run_full_scenario(&sc, &answer);

    char expect[256];
    snprintf(expect, sizeof expect, "Q=where is the key?|L=reading-left-%zu|R=reading-right-%zu", sc.left.n, sc.right.n);
    check(strcmp(pchie_buf_cstr(&answer), expect) == 0, "loop: composed answer is the expected deterministic text");

    check(sc.sys.swaps[PCHIE_IV_LEFT] == 1 && sc.sys.swaps[PCHIE_IV_RIGHT] == 1,
          "loop: journal-side swap count is exactly one per hemisphere");
    check(sc.li->swaps == 1 && sc.ri->swaps == 1, "loop: swap step invoked exactly once per consultation");
    check(sc.sys.consultations[PCHIE_IV_LEFT] == 1 && sc.sys.consultations[PCHIE_IV_RIGHT] == 1,
          "loop: each hemisphere consulted exactly once");
    check(sc.sr->composes == 1, "loop: metacognate composed exactly once");

    /* Independent feeds, proven at the port: each stub could only ever reach its own
     * stream (pointer identity), its own side, its own sample count. */
    check(sc.li->seen_stream == &sc.left && sc.li->seen_side == PCHIE_IV_LEFT && sc.li->seen_count == sc.left.n,
          "invariant: left hemisphere saw only the left stream, through its port");
    check(sc.ri->seen_stream == &sc.right && sc.ri->seen_side == PCHIE_IV_RIGHT && sc.ri->seen_count == sc.right.n,
          "invariant: right hemisphere saw only the right stream, through its port");
    check(sc.li->seen_stream != &sc.right && sc.ri->seen_stream != &sc.left,
          "invariant: neither hemisphere ever touched the other's stream");

    /* Subset/union at the metacognate: each reading alone is a proper subset of the
     * field; only their union, assembled by the metacognate, is the full picture. */
    const size_t npix = (size_t)IMG_W * IMG_H;
    check(!sc.sr->overlap, "invariant: the two readings are disjoint");
    check(sc.sr->left_px > 0 && sc.sr->left_px < npix, "invariant: left reading alone is a proper subset");
    check(sc.sr->right_px > 0 && sc.sr->right_px < npix, "invariant: right reading alone is a proper subset");
    check(sc.sr->union_px == npix, "invariant: full picture reconstructed at the metacognate (union = field)");

    /* Journal shape: 2 vision feeds + 1 tensor feed + query + 2x(consult,swap,reading)
     * + answer = 11 sealed records. */
    check(pchie_metacognate_system_journal_length(&sc.sys) == 11, "journal: 11 records sealed for feed+feed+answer");
    uint8_t head[32], zero[32] = {0};
    pchie_metacognate_system_journal_head(&sc.sys, head);
    check(memcmp(head, zero, 32) != 0, "journal: head is a real chain head");

    /* A second query: swap runs once per consultation, again; journal grows by 8. */
    pchie_buf answer2;
    pchie_buf_init(&answer2);
    check(pchie_metacognate_system_answer(&sc.sys, "and the door?", &answer2, &err), "loop: second query answered");
    check(sc.li->swaps == 2 && sc.ri->swaps == 2, "loop: swap count tracks consultations (2 each)");
    check(pchie_metacognate_system_journal_length(&sc.sys) == 19, "journal: second answer adds exactly 8 records");
    pchie_buf_free(&answer2);
    pchie_buf_free(&answer);
    scenario_free(&sc);
}

static void test_determinism(void) {
    scenario a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    pchie_err err;
    check(scenario_build(&a, &err) && scenario_build(&b, &err), "determinism: two identical scenarios build");
    pchie_buf aa, ab;
    pchie_buf_init(&aa);
    pchie_buf_init(&ab);
    run_full_scenario(&a, &aa);
    run_full_scenario(&b, &ab);
    check(aa.len == ab.len && memcmp(aa.data, ab.data, aa.len) == 0, "determinism: answers byte-identical across runs");
    uint8_t ha[32], hb[32];
    pchie_metacognate_system_journal_head(&a.sys, ha);
    pchie_metacognate_system_journal_head(&b.sys, hb);
    check(memcmp(ha, hb, 32) == 0, "determinism: journal heads identical across runs");
    char hex[65];
    pchie_hex(ha, 32, hex);
    printf("[METACOGNATE] journal head for the reference scenario: %s\n", hex);
    /* Rename compatibility pin (Dec 6, 2026): this head is byte-identical to the head
     * the same scenario sealed under the pre-rename (pchie_rec_*) build. The
     * metacognate rename changed identifiers and prose only... no event code values,
     * no sealed bytes... so a chain sealed before the rename verifies under the
     * renamed code. This check is that proof, kept. */
    check(strcmp(hex, "22247d30894d3c9775cb5d0e5c3a871e20a3c66a2aade33778b536cbd048464f") == 0,
          "rename: the reference journal head is unchanged from the pre-rename build (old chains verify)");
    pchie_buf_free(&aa);
    pchie_buf_free(&ab);
    scenario_free(&a);
    scenario_free(&b);
}

/* ---- text under the same law: split, feed, rebuild only at the metacognate ---- */
static void test_text_feed(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "text: scenario builds");
    static const char msg[] = "The metacognate alone reads whole.";
    pchie_it_stream lt, rt;
    pchie_it_stream_init(&lt, PCHIE_IV_LEFT);
    pchie_it_stream_init(&rt, PCHIE_IV_RIGHT);
    check(pchie_it_split((const uint8_t *)msg, sizeof msg - 1, &lt, &rt, &err), "text: split into hemisphere streams");
    const size_t j0 = pchie_metacognate_system_journal_length(&sc.sys);
    check(!pchie_metacognate_system_feed_text(&sc.sys, &rt, &lt, &err), "text: crossed text streams are refused");
    check(pchie_metacognate_system_feed_text(&sc.sys, &lt, &rt, &err), "text: feed accepted");
    check(pchie_metacognate_system_journal_length(&sc.sys) == j0 + 2, "text: the feed seals one record per hemisphere");
    /* Each port holds only its own side's characters. */
    const pchie_it_stream *pl = pchie_rec_feed_text(sc.sys.feed[PCHIE_IV_LEFT]);
    const pchie_it_stream *pr = pchie_rec_feed_text(sc.sys.feed[PCHIE_IV_RIGHT]);
    check(pl && pl->len == lt.len && memcmp(pl->bytes, lt.bytes, lt.len) == 0,
          "text: left port holds only the left characters");
    check(pr && pr->len == rt.len && memcmp(pr->bytes, rt.bytes, rt.len) == 0,
          "text: right port holds only the right characters");
    /* The whole text exists again only through the metacognate-side rebuild. */
    pchie_buf back;
    pchie_buf_init(&back);
    check(pchie_metacognate_system_rebuild_text(&sc.sys, &back, &err) && back.len == sizeof msg - 1 &&
              memcmp(back.data, msg, back.len) == 0,
          "text: the full text is rebuilt only at the metacognate, byte-exact");
    pchie_buf_free(&back);
    pchie_it_stream_free(&lt);
    pchie_it_stream_free(&rt);
    scenario_free(&sc);
}

/* ---- pillar sampling under the access law ---- */
typedef struct {
    bool refused_unattached;
    size_t len_after_first_sample;
    int li_sample_calls;
    size_t li_sampled_len, sample2_len, sample_all_len;
    bool sample_digest_matches;
    char first_text[128], second_text[128];
    int li_swaps_after_two;
    size_t journal_len;
    uint8_t journal_head[32];
} pillar_obs;

static void run_pillar_scenario(pillar_obs *o) {
    memset(o, 0, sizeof *o);
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    scenario_build(&sc, &err);
    pchie_rec_reading rd;
    pchie_rec_reading_init(&rd);
    o->refused_unattached =
        !pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);

    pchie_pillars *pp = pchie_pillars_new();
    pchie_metacognate_system_attach_pillars(&sc.sys, pp);
    pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One", &err);
    pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "name", &err);
    pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "temperament", "patient", &err);
    pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "vow", "wholeness only at the metacognate", &err);

    const size_t j0 = pchie_metacognate_system_journal_length(&sc.sys);
    pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);
    o->len_after_first_sample = pchie_metacognate_system_journal_length(&sc.sys) - j0;
    o->li_sample_calls = sc.li->sample_calls;
    o->li_sampled_len = sc.li->sampled_len;
    snprintf(o->first_text, sizeof o->first_text, "%s", pchie_buf_cstr(&rd.text));
    pchie_buf two, all;
    pchie_buf_init(&two);
    pchie_buf_init(&all);
    pchie_pillars_sample(pp, PCHIE_PILLAR_PERSONALITY, 2, &two, &err);
    pchie_pillars_sample(pp, PCHIE_PILLAR_PERSONALITY, 99, &all, &err);
    o->sample2_len = two.len;
    o->sample_all_len = all.len;
    uint8_t sd[32];
    pchie_sha256(two.data, two.len, sd);
    o->sample_digest_matches = memcmp(sd, sc.li->sample_digest, 32) == 0;
    pchie_buf_free(&two);
    pchie_buf_free(&all);
    pchie_rec_reading_free(&rd);

    pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);
    snprintf(o->second_text, sizeof o->second_text, "%s", pchie_buf_cstr(&rd.text));
    o->li_swaps_after_two = sc.li->swaps;
    pchie_rec_reading_free(&rd);

    pchie_metacognate_system_journal_head(&sc.sys, o->journal_head);
    o->journal_len = pchie_metacognate_system_journal_length(&sc.sys);
    pchie_pillars_free(pp);
    scenario_free(&sc);
}

static void test_pillar_sampling(void) {
    pillar_obs a, b;
    run_pillar_scenario(&a);
    check(a.refused_unattached, "pillars: sampling with no pillars attached is refused");
    /* (b) A metacognate-issued sample reaches the hemisphere; its interpretation returns. */
    check(a.li_sample_calls == 1, "pillars: the sample reached the left hemisphere (and only it)");
    check(strstr(a.first_text, "after-1-swaps") != NULL, "pillars: the interpretation returns, read under swap state 1");
    /* (a) Structural: the hemisphere was handed only the sample's bytes, byte-identical
     * to the metacognate's extraction, strictly less than the whole pillar. There is no
     * port or ops path from a hemisphere to the pillar itself: this is API shape. */
    check(a.li_sampled_len == a.sample2_len && a.sample2_len < a.sample_all_len,
          "pillars: the hemisphere received the sample, not the pillar (API shape)");
    check(a.sample_digest_matches, "pillars: the handed bytes are the metacognate's extraction");
    check(a.len_after_first_sample == 2, "pillars: one sampling seals swap + sample records in the journal");
    /* (c) After another swap, the same pillar samples to a different understanding. */
    check(a.li_swaps_after_two == 2 && strcmp(a.first_text, a.second_text) != 0 &&
              strstr(a.second_text, "after-2-swaps") != NULL,
          "pillars: the same pillar, re-sampled after a swap, reads differently");
    /* (d) The whole sampling history is deterministic in the journal. */
    run_pillar_scenario(&b);
    check(a.journal_len == b.journal_len && memcmp(a.journal_head, b.journal_head, 32) == 0,
          "pillars: sampling journal identical across repeated runs");
}

/* ---- the EMOTION pillar at the metacognate seam (Dec 6, 2026) ---- */
#define EMO_REC_MAX 1024
typedef struct {
    pchie_chain_record recs[EMO_REC_MAX];
    uint8_t *bufs[EMO_REC_MAX];
    size_t n;
} emo_journal_recorder;

static void emo_rec_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    emo_journal_recorder *jr = ctx;
    if (!r || jr->n >= EMO_REC_MAX) return;
    uint8_t *copy = malloc(r->payload_len ? r->payload_len : 1);
    if (!copy) return;
    memcpy(copy, r->payload, r->payload_len);
    jr->bufs[jr->n] = copy;
    jr->recs[jr->n].kind = r->kind;
    jr->recs[jr->n].payload = copy;
    jr->recs[jr->n].payload_len = r->payload_len;
    ++jr->n;
}
static void emo_rec_free(emo_journal_recorder *jr) {
    for (size_t i = 0; i < jr->n; ++i) free(jr->bufs[i]);
    jr->n = 0;
}

static void test_emotion_pillar(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "emotion: system builds");
    emo_journal_recorder jr;
    memset(&jr, 0, sizeof jr);
    sc.sys.journal.observer = emo_rec_observe;
    sc.sys.journal.observer_ctx = &jr;

    uint8_t vec[PCHIE_EMOTION_COUNT], back[PCHIE_EMOTION_COUNT];
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) vec[i] = (uint8_t)((i * 53 + 7) % 256);
    check(!pchie_metacognate_system_update_emotion(&sc.sys, vec, &err), "emotion: update with no pillars attached is refused");
    check(!pchie_metacognate_system_emotion(&sc.sys, back), "emotion: read with no pillars attached is refused");

    pchie_pillars *pp = pchie_pillars_new();
    pchie_metacognate_system_attach_pillars(&sc.sys, pp);
    const size_t j0 = pchie_metacognate_system_journal_length(&sc.sys);
    check(pchie_metacognate_system_update_emotion(&sc.sys, vec, &err), "emotion: the metacognate writes a full vector");
    check(pchie_metacognate_system_journal_length(&sc.sys) == j0 + PCHIE_EMOTION_COUNT,
          "emotion: the update seals one journaled pillar act per category (34)");
    bool recs_ok = jr.n == j0 + PCHIE_EMOTION_COUNT;
    for (size_t i = j0; i < jr.n && recs_ok; ++i)
        recs_ok = jr.recs[i].kind == PCHIE_REC_CUSTOM && jr.recs[i].payload_len > 2 &&
                  jr.recs[i].payload[0] == PCHIE_PILLAR_EV_PROPOSE && jr.recs[i].payload[1] == PCHIE_PILLAR_EMOTION;
    check(recs_ok, "emotion: the sealed acts are EMOTION proposals under the existing pillar journaling");
    check(pchie_metacognate_system_emotion(&sc.sys, back) && memcmp(vec, back, sizeof vec) == 0,
          "emotion: the vector reads back at the metacognate, byte for byte");
    uint8_t head[32];
    pchie_metacognate_system_journal_head(&sc.sys, head);
    pchie_hash_chain scratch;
    pchie_chain_init_sha256(&scratch);
    check(pchie_chain_verify(&scratch, jr.recs, jr.n, head, 32).ok,
          "emotion: the journal verifies against its head after the update");
    pchie_chain_destroy(&scratch);

    /* A hemisphere receives an EMOTION sample, and only a sample: the stub records
     * exactly the bytes it was handed, byte-identical to the metacognate's own
     * extraction of the first entries, never the pillar (the access law, unchanged). */
    pchie_rec_reading rd;
    pchie_rec_reading_init(&rd);
    check(pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_RIGHT, PCHIE_PILLAR_EMOTION, 4, &rd, &err) &&
              sc.ri->sample_calls == 1 && sc.ri->sampled_pillar == PCHIE_PILLAR_EMOTION,
          "emotion: a hemisphere receives an EMOTION sample through the sample path");
    pchie_buf four;
    pchie_buf_init(&four);
    pchie_pillars_sample(pp, PCHIE_PILLAR_EMOTION, 4, &four, &err);
    uint8_t sd[32];
    pchie_sha256(four.data, four.len, sd);
    check(sc.ri->sampled_len == four.len && four.len > 0 && memcmp(sd, sc.ri->sample_digest, 32) == 0,
          "emotion: the hemisphere got the sample bytes, not the pillar (API shape)");
    pchie_buf_free(&four);
    pchie_rec_reading_free(&rd);
    emo_rec_free(&jr);
    pchie_pillars_free(pp);
    scenario_free(&sc);
}

/* ---- the EMOTION EXCEPTION (JD, Dec 6, 2026): the top-level emotion file,
 * hemisphere-sourced, with the mood-directed intervention seam ----
 * Emotions well up from the hemispheres; mood, at the metacognate, is how they are
 * interpreted. Pinned here: contributions recorded with per-side provenance and a
 * journal that verifies against its head; the hemisphere read of the integrated
 * vector; the absence of any hemisphere write path (the read returns a copy and its
 * journal footprint is READ records for EMOTION only); the other pillars keeping
 * the original law; the paired verify (integrity + emotion/mood presented together)
 * and its failure on a tampered emotion file; and the intervention's hard boundary
 * (it seals one record and changes no emotion value, until the directed
 * hemisphere's next contribution arrives through the contribution path). */
static long find_event_from(const emo_journal_recorder *jr, uint8_t code, size_t from) {
    for (size_t i = from; i < jr->n; ++i)
        if (jr->recs[i].kind == PCHIE_REC_CUSTOM && jr->recs[i].payload_len > 0 && jr->recs[i].payload[0] == code)
            return (long)i;
    return -1;
}

static uint8_t *read_whole_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    for (;;) {
        if (n == cap) {
            cap *= 2;
            uint8_t *grown = realloc(buf, cap);
            if (!grown) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = grown;
        }
        const size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    fclose(f);
    *len_out = n;
    return buf;
}

static bool write_whole_file(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool ok = len == 0 || fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static void test_emotion_exception(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "emo-ex: system builds");
    emo_journal_recorder jr;
    memset(&jr, 0, sizeof jr);
    sc.sys.journal.observer = emo_rec_observe;
    sc.sys.journal.observer_ctx = &jr;

    uint8_t vecL[PCHIE_EMOTION_COUNT], vecR[PCHIE_EMOTION_COUNT], vecL2[PCHIE_EMOTION_COUNT];
    uint8_t out[PCHIE_EMOTION_COUNT], out2[PCHIE_EMOTION_COUNT];
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
        vecL[i] = (uint8_t)((i * 37 + 11) % 256);
        vecR[i] = (uint8_t)((i * 91 + 5) % 256);
        vecL2[i] = (uint8_t)((i * 53 + 200) % 256);
    }
    const int joy = pchie_pillars_emotion_index("Joy");
    vecL2[joy] = 200; /* the value the tamper test later edits in the saved file */

    /* With no self attached, every half of the exception refuses. */
    check(!pchie_metacognate_system_contribute_emotion(&sc.sys, PCHIE_IV_LEFT, vecL, &err),
          "emo-ex: a contribution with no pillars attached is refused");
    check(!pchie_metacognate_system_hemisphere_emotion(&sc.sys, PCHIE_IV_LEFT, out),
          "emo-ex: a hemisphere read with no pillars attached is refused");
    check(!pchie_metacognate_system_intervene(&sc.sys, PCHIE_IV_LEFT, "settle", &err),
          "intervention: with no pillars attached is refused (it is issued from mood)");
    pchie_buf mood0;
    pchie_buf_init(&mood0);
    check(!pchie_metacognate_system_verify_emotion_mood(&sc.sys, "/tmp", out, &mood0, &err),
          "verify: with no pillars attached is refused");
    pchie_buf_free(&mood0);

    pchie_pillars *pp = pchie_pillars_new();
    pchie_metacognate_system_attach_pillars(&sc.sys, pp);
    check(pchie_pillars_mood_set(pp, "valence", 35, &err) && pchie_pillars_mood_set(pp, "arousal", -20, &err),
          "emo-ex: mood axes set at the metacognate (the interpretation the pair will show)");

    /* (a) Contributions: sealed provenance first, then the recording itself. */
    size_t j0 = jr.n;
    check(pchie_metacognate_system_contribute_emotion(&sc.sys, PCHIE_IV_LEFT, vecL, &err),
          "emo-ex: the LEFT hemisphere's contribution is recorded");
    check(jr.n == j0 + 1 + PCHIE_EMOTION_COUNT, "emo-ex: a contribution seals 1 provenance record + 34 proposals");
    const pchie_chain_record *cr = &jr.recs[j0];
    check(cr->kind == PCHIE_REC_CUSTOM && cr->payload_len == (size_t)(2 + PCHIE_EMOTION_COUNT) &&
              cr->payload[0] == PCHIE_META_EV_EMOTION_CONTRIB && cr->payload[1] == PCHIE_IV_LEFT &&
              memcmp(cr->payload + 2, vecL, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: the provenance record names the LEFT side and carries its vector");
    bool props_ok = true;
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
        const pchie_chain_record *pr = &jr.recs[j0 + 1 + (size_t)i];
        props_ok = props_ok && pr->kind == PCHIE_REC_CUSTOM && pr->payload_len > 2 &&
                   pr->payload[0] == PCHIE_PILLAR_EV_PROPOSE && pr->payload[1] == PCHIE_PILLAR_EMOTION;
    }
    check(props_ok, "emo-ex: the recording lands as 34 EMOTION proposals under the existing pillar journaling");
    j0 = jr.n;
    check(pchie_metacognate_system_contribute_emotion(&sc.sys, PCHIE_IV_RIGHT, vecR, &err),
          "emo-ex: the RIGHT hemisphere's contribution is recorded");
    cr = &jr.recs[j0];
    check(jr.n == j0 + 1 + PCHIE_EMOTION_COUNT && cr->payload[0] == PCHIE_META_EV_EMOTION_CONTRIB &&
              cr->payload[1] == PCHIE_IV_RIGHT && memcmp(cr->payload + 2, vecR, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: the second provenance record names the RIGHT side and its vector");
    uint8_t head[32];
    pchie_metacognate_system_journal_head(&sc.sys, head);
    pchie_hash_chain scratch;
    pchie_chain_init_sha256(&scratch);
    check(pchie_chain_verify(&scratch, jr.recs, jr.n, head, 32).ok,
          "emo-ex: the journal verifies against its head after both contributions");
    pchie_chain_destroy(&scratch);
    check(pchie_metacognate_system_emotion(&sc.sys, out) && memcmp(out, vecR, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: the integrated record holds the latest contribution, category by category");

    /* (b) The hemisphere read: the integrated vector, the same for both sides. */
    check(pchie_metacognate_system_hemisphere_emotion(&sc.sys, PCHIE_IV_LEFT, out) &&
              memcmp(out, vecR, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: the LEFT hemisphere reads the integrated vector");
    check(pchie_metacognate_system_hemisphere_emotion(&sc.sys, PCHIE_IV_RIGHT, out2) &&
              memcmp(out2, vecR, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: the RIGHT hemisphere reads the same record (one top-level file)");
    check(!pchie_metacognate_system_hemisphere_emotion(&sc.sys, 2, out), "emo-ex: a bad side is refused the read");
    check(!pchie_metacognate_system_contribute_emotion(&sc.sys, 2, vecL, &err),
          "emo-ex: a contribution from a bad side is refused");

    /* (c) No hemisphere write path: the read hands out a copy, and its entire
     * journal footprint is EMOTION READ records... no PROPOSE, no AMEND, nothing a
     * write would leave behind. (There is also no write entry point to call: the
     * hemisphere side of the API is this getter and the contribution path, whose
     * writes are the metacognate's, sealed with provenance above.) */
    uint8_t dig_before[32], dig_after[32];
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_before);
    j0 = jr.n;
    check(pchie_metacognate_system_hemisphere_emotion(&sc.sys, PCHIE_IV_LEFT, out), "emo-ex: hemisphere read (write-path pin)");
    bool reads_only = jr.n == j0 + PCHIE_EMOTION_COUNT;
    for (size_t i = j0; i < jr.n; ++i)
        reads_only = reads_only && jr.recs[i].payload_len > 2 && jr.recs[i].payload[0] == PCHIE_PILLAR_EV_READ &&
                     jr.recs[i].payload[1] == PCHIE_PILLAR_EMOTION;
    check(reads_only, "emo-ex: a hemisphere read journals only EMOTION READ records (no write of any kind)");
    out[0] ^= 0xFF;
    out[joy] ^= 0xFF; /* scribble on the copy the read handed out */
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_after);
    check(memcmp(dig_before, dig_after, 32) == 0 &&
              pchie_metacognate_system_hemisphere_emotion(&sc.sys, PCHIE_IV_LEFT, out2) &&
              memcmp(out2, vecR, PCHIE_EMOTION_COUNT) == 0,
          "emo-ex: scribbling on the returned copy changes nothing (read-only by construction)");

    /* (f) The other pillars keep the original law: MOOD reaches a hemisphere only
     * as a sample the metacognate issues, sealed as such. */
    pchie_rec_reading rd;
    pchie_rec_reading_init(&rd);
    j0 = jr.n;
    check(pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_RIGHT, PCHIE_PILLAR_MOOD, 4, &rd, &err) &&
              sc.ri->sample_calls == 1 && sc.ri->sampled_pillar == PCHIE_PILLAR_MOOD,
          "emo-ex: MOOD still reaches a hemisphere only as a metacognate-issued sample");
    const long sev = find_event_from(&jr, PCHIE_META_EV_PILLAR_SAMPLE, j0);
    check(sev >= 0 && jr.recs[sev].payload_len > 2 && jr.recs[sev].payload[2] == PCHIE_PILLAR_MOOD,
          "emo-ex: the mood sample is sealed as a metacognate-issued sample event");
    pchie_rec_reading_free(&rd);

    /* The intervention: one sealed record, no emotion value moved. */
    uint8_t v_before[PCHIE_EMOTION_COUNT], v_after[PCHIE_EMOTION_COUNT];
    check(pchie_metacognate_system_emotion(&sc.sys, v_before), "intervention: vector read before");
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_before);
    j0 = jr.n;
    check(pchie_metacognate_system_intervene(&sc.sys, PCHIE_IV_LEFT, "settle toward calm", &err),
          "intervention: the metacognate directs the LEFT hemisphere");
    check(jr.n == j0 + 1, "intervention: exactly one record is sealed, and nothing else");
    const pchie_chain_record *ir = &jr.recs[j0];
    const char *intent = "settle toward calm";
    check(ir->kind == PCHIE_REC_CUSTOM && ir->payload_len == 6 + strlen(intent) &&
              ir->payload[0] == PCHIE_META_EV_INTERVENTION && ir->payload[1] == PCHIE_IV_LEFT &&
              memcmp(ir->payload + 6, intent, strlen(intent)) == 0,
          "intervention: the record names the side and carries only the intent descriptor");
    check(pchie_metacognate_system_emotion(&sc.sys, v_after) && memcmp(v_before, v_after, PCHIE_EMOTION_COUNT) == 0,
          "intervention: the emotion vector is byte-identical before and after");
    pchie_pillars_digest(pp, PCHIE_PILLAR_EMOTION, dig_after);
    check(memcmp(dig_before, dig_after, 32) == 0, "intervention: the emotion pillar is untouched (digest identical)");
    j0 = jr.n;
    char long_intent[PCHIE_META_INTERVENTION_INTENT_MAX + 2];
    memset(long_intent, 'x', sizeof long_intent - 1);
    long_intent[sizeof long_intent - 1] = '\0';
    check(!pchie_metacognate_system_intervene(&sc.sys, 2, "settle", &err) &&
              !pchie_metacognate_system_intervene(&sc.sys, PCHIE_IV_LEFT, NULL, &err) &&
              !pchie_metacognate_system_intervene(&sc.sys, PCHIE_IV_LEFT, long_intent, &err) && jr.n == j0,
          "intervention: bad side, missing intent, over-long intent refused, nothing sealed");
    /* The record changes only when the directed hemisphere contributes again. */
    check(pchie_metacognate_system_contribute_emotion(&sc.sys, PCHIE_IV_LEFT, vecL2, &err),
          "intervention: the directed hemisphere's next contribution is recorded");
    check(pchie_metacognate_system_emotion(&sc.sys, out) && memcmp(out, vecL2, PCHIE_EMOTION_COUNT) == 0,
          "intervention: the record now reflects the new contribution");
    const long cev = find_event_from(&jr, PCHIE_META_EV_EMOTION_CONTRIB, j0);
    check(cev >= 0 && jr.recs[cev].payload[1] == PCHIE_IV_LEFT &&
              memcmp(jr.recs[cev].payload + 2, vecL2, PCHIE_EMOTION_COUNT) == 0,
          "intervention: the new contribution carries LEFT provenance");

    /* (e) + (d): the paired verify, then the tampered file. */
    char dir[] = "/tmp/pchie-emo-ex-XXXXXX";
    check(mkdtemp(dir) != NULL, "verify: temp dir for the self files");
    check(pchie_pillars_save(pp, dir, &err), "verify: the self is saved");
    pchie_buf mood_bytes, mood_direct;
    pchie_buf_init(&mood_bytes);
    pchie_buf_init(&mood_direct);
    check(pchie_metacognate_system_verify_emotion_mood(&sc.sys, dir, out, &mood_bytes, &err) &&
              memcmp(out, vecL2, PCHIE_EMOTION_COUNT) == 0,
          "verify: the untampered record verifies and returns the current vector");
    pchie_pillars_sample(pp, PCHIE_PILLAR_MOOD, (size_t)-1, &mood_direct, &err);
    int mv = 0, ma = 0;
    check(mood_bytes.len == mood_direct.len && memcmp(mood_bytes.data, mood_direct.data, mood_bytes.len) == 0 &&
              pchie_pillars_mood_get(pp, "valence", &mv) && mv == 35 &&
              pchie_pillars_mood_get(pp, "arousal", &ma) && ma == -20,
          "verify: the same call returns the current mood axes (the pair, presented together)");
    pchie_buf_free(&mood_direct);
    /* A value-level tamper that keeps the canonical format: Joy 200 -> 201. */
    char epath[1200];
    snprintf(epath, sizeof epath, "%s/emotion.pchie", dir);
    size_t flen = 0;
    uint8_t *fbytes = read_whole_file(epath, &flen);
    check(fbytes != NULL, "verify: the saved emotion file is read back for tampering");
    bool tampered = false;
    if (fbytes) {
        const char needle[] = "Joy\n200\n";
        for (size_t i = 0; i + sizeof needle - 1 <= flen && !tampered; ++i)
            if (memcmp(fbytes + i, needle, sizeof needle - 1) == 0) {
                fbytes[i + 4 + 2] = '1'; /* the final digit of the stored 200 */
                tampered = write_whole_file(epath, fbytes, flen);
            }
        free(fbytes);
    }
    check(tampered, "verify: the emotion file is tampered on disk (Joy 200 -> 201)");
    pchie_buf mood2;
    pchie_buf_init(&mood2);
    check(!pchie_metacognate_system_verify_emotion_mood(&sc.sys, dir, out, &mood2, &err),
          "verify: the tampered emotion file fails verification (digest mismatch)");
    pchie_buf_free(&mood2);
    check(pchie_pillars_save(pp, dir, &err) &&
              pchie_metacognate_system_verify_emotion_mood(&sc.sys, dir, out, &mood_bytes, &err),
          "verify: the restored record verifies again");
    pchie_buf_free(&mood_bytes);
    static const char *const files[5] = {"personality.pchie", "preferences.pchie", "memory.pchie", "mood.pchie",
                                         "emotion.pchie"};
    for (int i = 0; i < 5; ++i) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", dir, files[i]);
        remove(p);
    }
    emo_rec_free(&jr);
    pchie_pillars_free(pp);
    scenario_free(&sc);
}

/* ---- the consultation path carries contributions (the exception in the flow) ----
 * An interpreter that wells up emotion during a consultation reports it on its
 * reading; the system records it as that side's contribution before compose. */
typedef struct {
    char label[16];
    int swaps;
    bool report;
    uint8_t vec[PCHIE_EMOTION_COUNT];
} emo_interp;

static bool emo_swap(void *self, pchie_err *err) {
    (void)err;
    ++((emo_interp *)self)->swaps;
    return true;
}
static bool emo_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    emo_interp *st = self;
    (void)err;
    char text[64];
    snprintf(text, sizeof text, "emo-reading-%s", st->label);
    if (!pchie_rec_reading_from_feed(out, feed, text)) return false;
    if (st->report) {
        out->has_emotion = true;
        memcpy(out->emotion, st->vec, sizeof st->vec);
    }
    return true;
}
static const char *emo_name(const void *self) { return ((const emo_interp *)self)->label; }
static void emo_destroy(void *self) { free(self); }
static const pchie_rec_interp_ops emo_ops = {emo_swap, emo_interpret, NULL, emo_name, emo_destroy, NULL};

static pchie_rec_interpreter make_emo_interp(const char *label, const uint8_t vec[PCHIE_EMOTION_COUNT], bool report) {
    emo_interp *st = calloc(1, sizeof *st);
    snprintf(st->label, sizeof st->label, "%s", label);
    st->report = report;
    memcpy(st->vec, vec, sizeof st->vec);
    pchie_rec_interpreter it = {&emo_ops, st};
    return it;
}

static void test_emotion_consultation(void) {
    pchie_err err;
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, IMG_W, IMG_H);
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, &err), "emo-consult: streams generated");
    uint8_t vecEL[PCHIE_EMOTION_COUNT], vecER[PCHIE_EMOTION_COUNT];
    for (int i = 0; i < PCHIE_EMOTION_COUNT; ++i) {
        vecEL[i] = (uint8_t)((i * 29 + 3) % 256);
        vecER[i] = (uint8_t)((i * 71 + 17) % 256);
    }
    pchie_rec_interpreter li = make_emo_interp("left", vecEL, true);
    pchie_rec_interpreter ri = make_emo_interp("right", vecER, true);
    stub_meta *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sr};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "emo-consult: system builds");
    emo_journal_recorder jr;
    memset(&jr, 0, sizeof jr);
    sys.journal.observer = emo_rec_observe;
    sys.journal.observer_ctx = &jr;
    check(pchie_metacognate_system_feed_vision(&sys, &left, &right, &err), "emo-consult: vision fed");
    pchie_buf answer;
    pchie_buf_init(&answer);
    check(!pchie_metacognate_system_answer(&sys, "how do you feel?", &answer, &err),
          "emo-consult: emotion reported with no self attached refuses the answer (never vanishes)");
    pchie_pillars *pp = pchie_pillars_new();
    pchie_metacognate_system_attach_pillars(&sys, pp);
    check(pchie_metacognate_system_answer(&sys, "how do you feel?", &answer, &err), "emo-consult: the query is answered");
    const long c1 = find_event_from(&jr, PCHIE_META_EV_EMOTION_CONTRIB, 0);
    const long c2 = c1 >= 0 ? find_event_from(&jr, PCHIE_META_EV_EMOTION_CONTRIB, (size_t)c1 + 1) : -1;
    check(c1 >= 0 && jr.recs[c1].payload[1] == PCHIE_IV_LEFT &&
              memcmp(jr.recs[c1].payload + 2, vecEL, PCHIE_EMOTION_COUNT) == 0,
          "emo-consult: the LEFT contribution rode its reading, with provenance");
    check(c2 >= 0 && jr.recs[c2].payload[1] == PCHIE_IV_RIGHT &&
              memcmp(jr.recs[c2].payload + 2, vecER, PCHIE_EMOTION_COUNT) == 0,
          "emo-consult: the RIGHT contribution rode its reading, with provenance");
    uint8_t out[PCHIE_EMOTION_COUNT];
    check(pchie_metacognate_system_emotion(&sys, out) && memcmp(out, vecER, PCHIE_EMOTION_COUNT) == 0,
          "emo-consult: the integrated record holds the last-recorded (right) contribution");
    uint8_t head[32];
    pchie_metacognate_system_journal_head(&sys, head);
    pchie_hash_chain scratch;
    pchie_chain_init_sha256(&scratch);
    check(pchie_chain_verify(&scratch, jr.recs, jr.n, head, 32).ok,
          "emo-consult: the journal verifies against its head");
    pchie_chain_destroy(&scratch);
    pchie_buf_free(&answer);
    emo_rec_free(&jr);
    pchie_pillars_free(pp);
    pchie_metacognate_system_destroy(&sys);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

/* ---- JD's acceptance signature, pre-validated: detail in the middle, blur at the edges ---- */
static void test_reconstruction_signature(void) {
    enum { W = 96, H = 96 };
    static uint8_t image[W * H];
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            image[(size_t)y * W + x] = (uint8_t)((x * 37 + y * 91 + ((x ^ y) & 7) * 13) % 256);
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, W, H);
    p.band_radius = 12; /* fovea: bands of 12 px, groups 1,2,3,... px ceiling */
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    pchie_err err;
    check(pchie_iv_generate(&p, &left, &right, &err), "recon: foveated streams generated for 96x96");

    pchie_rec_interpreter li = make_interp(PCHIE_IV_LEFT, "left");
    pchie_rec_interpreter ri = make_interp(PCHIE_IV_RIGHT, "right");
    stub_interp *sli = li.self, *sri = ri.self;
    sli->image = image;
    sli->img_w = W;
    sli->img_h = H;
    sri->image = image;
    sri->img_w = W;
    sri->img_h = H;
    stub_meta *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, W, H);
    sr->geom.band_radius = 12;
    sr->image = image;
    sr->agg_left = sli;
    sr->agg_right = sri;
    pchie_metacognate rec = {&stub_meta_recon_ops, sr};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "recon: system builds");
    check(pchie_metacognate_system_feed_vision(&sys, &left, &right, &err), "recon: vision fed");
    pchie_buf answer;
    pchie_buf_init(&answer);
    check(pchie_metacognate_system_answer(&sys, "what do you see?", &answer, &err), "recon: metacognate produces its picture");
    printf("[METACOGNATE] recon errors: center=%.3f periphery=%.3f (mean abs, 0..255)\n", sr->center_err,
           sr->periph_err);
    check(sr->periph_err > 0, "recon: the periphery is genuinely blurred (aggregate error > 0)");
    check(sr->center_err < sr->periph_err, "recon: DETAIL IN THE MIDDLE, BLUR AT THE EDGES (center error < periphery)");
    check(sr->holes_left > 0 && sr->holes_right > 0,
          "recon: neither hemisphere's reading alone reconstructs the picture (holes on both sides)");
    pchie_buf_free(&answer);
    pchie_metacognate_system_destroy(&sys);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

/* ---- P5 swap isolation: the contract expectation, pinned ----
 * The adapter contract (metacognate.h) now carries an explicit duty: swap() resets the
 * interpreter's context, KV cache included, so no context leaks between hemispheres or
 * across consultations. The harness cannot reach inside a real adapter to enforce that;
 * what it can do is state the duty and prove the flow exercises it. These stubs model
 * the hard case: BOTH hemisphere slots backed by ONE shared engine context cell, so if
 * a swap ever failed to reset, the left consultation's residue would be sitting in the
 * cell when the right hemisphere interprets. interpret records the residue it found,
 * then leaves its own side's residue behind, the way a real KV cache would. */
typedef struct {
    char marker[64]; /* the shared engine's live context; empty means clean */
} ctx_cell;

typedef struct {
    ctx_cell *cell;
    char label[16];
    int swaps, interprets;
    int found_dirty;     /* interprets that began over someone else's residue */
    char last_found[64]; /* the residue the most recent interpret found */
    int loads;           /* directed pack loads received */
    char loaded_pack[128]; /* the pack the most recent directed load named */
} ctx_interp;

static int g_ctx_destroyed = 0; /* ctx_destroy calls, for the replacement tests */

static bool ctx_swap_reset(void *self, pchie_err *err) {
    ctx_interp *ci = self;
    (void)err;
    ++ci->swaps;
    ci->cell->marker[0] = '\0'; /* the duty: reset the context, KV cache included */
    return true;
}
static bool ctx_swap_leaky(void *self, pchie_err *err) {
    ctx_interp *ci = self;
    (void)err;
    ++ci->swaps;
    return true; /* control stub: swaps the precision but never resets the context */
}
static bool ctx_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    ctx_interp *ci = self;
    (void)err;
    ++ci->interprets;
    snprintf(ci->last_found, sizeof ci->last_found, "%s", ci->cell->marker);
    if (ci->cell->marker[0] != '\0') ++ci->found_dirty;
    char text[96];
    snprintf(text, sizeof text, "ctx-reading-%s", ci->label);
    if (!pchie_rec_reading_from_feed(out, feed, text)) return false;
    snprintf(ci->cell->marker, sizeof ci->cell->marker, "%s-context", ci->label);
    return true;
}
static const char *ctx_name(const void *self) { return ((const ctx_interp *)self)->label; }
static void ctx_destroy(void *self) {
    ++g_ctx_destroyed;
    free(self); /* the shared cell is the test's, not the stub's */
}
static const pchie_rec_interp_ops ctx_ops_reset = {ctx_swap_reset, ctx_interpret, NULL, ctx_name, ctx_destroy, NULL};
static const pchie_rec_interp_ops ctx_ops_leaky = {ctx_swap_leaky, ctx_interpret, NULL, ctx_name, ctx_destroy, NULL};

/* Directed pack loads over the same shared context: the honoring variant applies the
 * P5 reset duty at the rebind, exactly as swap does; the leaky control binds the pack
 * and leaves the context alone, so the residue a load was supposed to clear stays
 * visible in the cell for the checks to see. */
static bool ctx_load_pack_reset(void *self, const char *pack_path, pchie_err *err) {
    ctx_interp *ci = self;
    (void)err;
    ++ci->loads;
    snprintf(ci->loaded_pack, sizeof ci->loaded_pack, "%s", pack_path);
    ci->cell->marker[0] = '\0'; /* the duty: the new pack starts over a clean context */
    return true;
}
static bool ctx_load_pack_leaky(void *self, const char *pack_path, pchie_err *err) {
    ctx_interp *ci = self;
    (void)err;
    ++ci->loads;
    snprintf(ci->loaded_pack, sizeof ci->loaded_pack, "%s", pack_path);
    return true; /* control stub: binds the pack but never resets the context */
}
static const pchie_rec_interp_ops ctx_ops_directed = {ctx_swap_reset, ctx_interpret, NULL, ctx_name, ctx_destroy,
                                                      ctx_load_pack_reset};
static const pchie_rec_interp_ops ctx_ops_directed_leaky = {ctx_swap_reset, ctx_interpret, NULL, ctx_name, ctx_destroy,
                                                            ctx_load_pack_leaky};

static pchie_rec_interpreter make_ctx_interp(const pchie_rec_interp_ops *ops, ctx_cell *cell, const char *label) {
    ctx_interp *ci = calloc(1, sizeof *ci);
    ci->cell = cell;
    snprintf(ci->label, sizeof ci->label, "%s", label);
    pchie_rec_interpreter it = {ops, ci};
    return it;
}

static void test_swap_isolation(void) {
    pchie_err err;
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, IMG_W, IMG_H);
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, &err), "swap isolation: streams generated");

    /* Contract-honoring adapters over one shared context: no residue may cross. */
    ctx_cell cell = {{0}};
    ctx_interp *cl = calloc(1, sizeof *cl), *cr = calloc(1, sizeof *cr);
    cl->cell = &cell;
    cr->cell = &cell;
    snprintf(cl->label, sizeof cl->label, "left");
    snprintf(cr->label, sizeof cr->label, "right");
    pchie_rec_interpreter li = {&ctx_ops_reset, cl}, ri = {&ctx_ops_reset, cr};
    stub_meta *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sr};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "swap isolation: system builds over a shared context");
    check(pchie_metacognate_system_feed_vision(&sys, &left, &right, &err), "swap isolation: vision fed");
    pchie_buf a1, a2;
    pchie_buf_init(&a1);
    pchie_buf_init(&a2);
    check(pchie_metacognate_system_answer(&sys, "first?", &a1, &err), "swap isolation: first query answered");
    check(cl->interprets == 1 && cr->interprets == 1 && cl->found_dirty == 0 && cr->found_dirty == 0,
          "swap isolation: each hemisphere interpreted over a clean context (shared cell)");
    check(strcmp(cell.marker, "right-context") == 0,
          "swap isolation: residue really is left behind (the right side's), so a missing reset would show");
    check(pchie_metacognate_system_answer(&sys, "second?", &a2, &err), "swap isolation: second query answered");
    check(cl->swaps == 2 && cr->swaps == 2 && cl->found_dirty == 0 && cr->found_dirty == 0,
          "swap isolation: no stale context survives into the next consultation either");
    pchie_buf_free(&a1);
    pchie_buf_free(&a2);
    pchie_metacognate_system_destroy(&sys);

    /* Control: the same flow with a swap that does NOT reset provably leaks, which is
     * what makes the checks above a test rather than a hope. */
    ctx_cell cell2 = {{0}};
    ctx_interp *bl = calloc(1, sizeof *bl), *br = calloc(1, sizeof *br);
    bl->cell = &cell2;
    br->cell = &cell2;
    snprintf(bl->label, sizeof bl->label, "left");
    snprintf(br->label, sizeof br->label, "right");
    pchie_rec_interpreter bli = {&ctx_ops_leaky, bl}, bri = {&ctx_ops_leaky, br};
    stub_meta *sr2 = calloc(1, sizeof *sr2);
    pchie_iv_params_defaults(&sr2->geom, IMG_W, IMG_H);
    pchie_metacognate rec2 = {&stub_meta_ops, sr2};
    pchie_metacognate_system sys2;
    check(pchie_metacognate_system_init(&sys2, bli, bri, rec2, &err), "swap isolation: control system builds");
    check(pchie_metacognate_system_feed_vision(&sys2, &left, &right, &err), "swap isolation: control vision fed");
    pchie_buf a3;
    pchie_buf_init(&a3);
    check(pchie_metacognate_system_answer(&sys2, "first?", &a3, &err), "swap isolation: control query answered");
    check(br->found_dirty == 1 && strcmp(br->last_found, "left-context") == 0,
          "swap isolation: control proves the leak is real when swap skips the reset");
    pchie_buf_free(&a3);
    pchie_metacognate_system_destroy(&sys2);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

/* ---- directed pack switch: the harness names the pack and the hemisphere ----
 * (Dec 6, 2026: the switching audit's gap 2.) Where swap is an undirected poke, the
 * directed load says "bind THIS pack in THIS hemisphere", journals the direction, and
 * carries the P5 reset duty into the rebind. Pinned here with the shared-context
 * stubs: after a consultation leaves the right side's residue in the cell, a directed
 * load of the left hemisphere must leave the cell clean, and the leaky control shows
 * the residue when the load's reset is skipped. */
static void test_directed_switch(void) {
    pchie_err err;
    /* An interpreter without a load_pack op refuses, and nothing is journaled. */
    scenario sc;
    memset(&sc, 0, sizeof sc);
    check(scenario_build(&sc, &err), "directed switch: scenario builds");
    const size_t js = pchie_metacognate_system_journal_length(&sc.sys);
    check(!pchie_metacognate_system_switch_hemisphere_pack(&sc.sys, PCHIE_IV_LEFT, "packs/nemotron-u8.nq2", &err),
          "directed switch: an interpreter with no load_pack op refuses");
    check(pchie_metacognate_system_journal_length(&sc.sys) == js, "directed switch: the refusal leaves the journal untouched");
    check(!pchie_metacognate_system_switch_hemisphere_pack(&sc.sys, 2, "packs/nemotron-u8.nq2", &err),
          "directed switch: a bad side is refused");
    scenario_free(&sc);

    pchie_iv_params p;
    pchie_iv_params_defaults(&p, IMG_W, IMG_H);
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, &err), "directed switch: streams generated");
    /* A switch streams and verifies the pack it names, so it needs a real one. */
    check(nq2_test_pack_write(SWITCH_PACK, 8, 0, NULL), "directed switch: a small U8 pack is written");

    /* Contract-honoring adapters over one shared context. */
    ctx_cell cell = {{0}};
    pchie_rec_interpreter li = make_ctx_interp(&ctx_ops_directed, &cell, "left");
    pchie_rec_interpreter ri = make_ctx_interp(&ctx_ops_directed, &cell, "right");
    ctx_interp *cl = li.self, *cr = ri.self;
    stub_meta *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sr};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "directed switch: system builds");
    check(pchie_metacognate_system_feed_vision(&sys, &left, &right, &err), "directed switch: vision fed");
    pchie_buf a1;
    pchie_buf_init(&a1);
    check(pchie_metacognate_system_answer(&sys, "first?", &a1, &err), "directed switch: first query answered");
    check(strcmp(cell.marker, "right-context") == 0, "directed switch: the shared context holds residue to clear");
    const size_t j1 = pchie_metacognate_system_journal_length(&sys);
    check(pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, SWITCH_PACK, &err),
          "directed switch: the left hemisphere accepts the named pack");
    check(cl->loads == 1 && strcmp(cl->loaded_pack, SWITCH_PACK) == 0,
          "directed switch: the named pack reached the named hemisphere");
    check(cr->loads == 0, "directed switch: the other hemisphere was not directed");
    check(cell.marker[0] == '\0', "directed switch: the load resets the context (P5 duty at the rebind)");
    check(pchie_metacognate_system_journal_length(&sys) == j1 + 2,
          "directed switch: the direction and its outcome seal exactly two records");
    check(pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->loaded &&
              pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->bits == 8,
          "directed switch: the side's recorded identity is the pack it was switched to");
    pchie_buf a2;
    pchie_buf_init(&a2);
    check(pchie_metacognate_system_answer(&sys, "second?", &a2, &err) && cl->found_dirty == 0 && cr->found_dirty == 0,
          "directed switch: consultations continue clean under the new pack");
    pchie_buf_free(&a1);
    pchie_buf_free(&a2);
    pchie_metacognate_system_destroy(&sys);

    /* Control: a load_pack that binds without resetting leaves the residue sitting in
     * the cell, which is what makes the cleared-cell check above a test. */
    ctx_cell cell2 = {{0}};
    pchie_rec_interpreter bli = make_ctx_interp(&ctx_ops_directed_leaky, &cell2, "left");
    pchie_rec_interpreter bri = make_ctx_interp(&ctx_ops_directed, &cell2, "right");
    ctx_interp *bl = bli.self;
    stub_meta *sr2 = calloc(1, sizeof *sr2);
    pchie_iv_params_defaults(&sr2->geom, IMG_W, IMG_H);
    pchie_metacognate rec2 = {&stub_meta_ops, sr2};
    pchie_metacognate_system sys2;
    check(pchie_metacognate_system_init(&sys2, bli, bri, rec2, &err), "directed switch: control system builds");
    check(pchie_metacognate_system_feed_vision(&sys2, &left, &right, &err), "directed switch: control vision fed");
    pchie_buf a3;
    pchie_buf_init(&a3);
    check(pchie_metacognate_system_answer(&sys2, "first?", &a3, &err), "directed switch: control query answered");
    check(pchie_metacognate_system_switch_hemisphere_pack(&sys2, PCHIE_IV_LEFT, SWITCH_PACK, &err) &&
              bl->loads == 1 && strcmp(cell2.marker, "right-context") == 0,
          "directed switch: control proves the leak is visible when a load skips the reset");
    pchie_buf_free(&a3);
    pchie_metacognate_system_destroy(&sys2);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
    remove(SWITCH_PACK);
}

/* ---- the directed switch is transactional (code review C1, Dec 7, 2026) ----
 * A pack that does not verify is refused before anything is sealed or bound; a bound switch
 * seals its outcome and updates the side's identity; an adapter that fails seals a failed
 * outcome and leaves the side's identity as it was. */
typedef struct {
    uint8_t last_event, last_outcome;
    size_t records;
} switch_watch;
static void switch_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    switch_watch *w = ctx;
    ++w->records;
    w->last_event = r->payload_len > 0 ? r->payload[0] : 0;
    w->last_outcome = r->payload_len > 2 ? r->payload[2] : 0xff;
}
static bool ctx_load_pack_fail(void *self, const char *pack_path, pchie_err *err) {
    ctx_interp *ci = self;
    (void)pack_path;
    ++ci->loads; /* asked, but keeps the pack it had (loaded_pack is left alone) */
    if (err) pchie_err_set(err, "stub: the engine could not take this pack");
    return false;
}
static const pchie_rec_interp_ops ctx_ops_directed_failing = {ctx_swap_reset, ctx_interpret, NULL, ctx_name, ctx_destroy,
                                                              ctx_load_pack_fail};
static void test_directed_switch_transaction(void) {
    pchie_err err;
    pchie_err_clear(&err);
    uint64_t coff = 0;
    check(nq2_test_pack_write(SWITCH_PACK, 8, 0, NULL) && nq2_test_pack_write(SWITCH_BAD_PACK, 8, 0, &coff) &&
              nq2_test_pack_damage(SWITCH_BAD_PACK, coff),
          "switch transaction: a good pack and a damaged pack of the same size are written");
    ctx_cell cell = {{0}};
    pchie_rec_interpreter li = make_ctx_interp(&ctx_ops_directed, &cell, "left");
    pchie_rec_interpreter ri = make_ctx_interp(&ctx_ops_directed_failing, &cell, "right");
    ctx_interp *cl = li.self, *cr = ri.self;
    stub_meta *sm = calloc(1, sizeof *sm);
    pchie_iv_params_defaults(&sm->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sm};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "switch transaction: system builds");
    switch_watch w = {0, 0, 0};
    sys.journal.observer = switch_observe;
    sys.journal.observer_ctx = &w;

    const size_t j0 = pchie_metacognate_system_journal_length(&sys);
    check(!pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, SWITCH_BAD_PACK, &err),
          "switch transaction: a pack that fails verification is refused");
    check(pchie_metacognate_system_journal_length(&sys) == j0 && cl->loads == 0 &&
              !pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT)->loaded,
          "switch transaction: the refusal seals nothing, binds nothing and records no identity");

    pchie_nq2_pack *hdr = NULL;
    uint64_t gen = 0;
    if (pchie_nq2_open(SWITCH_PACK, &hdr, &err)) {
        gen = pchie_nq2_generation(hdr);
        pchie_nq2_close(hdr);
    }
    check(pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_LEFT, SWITCH_PACK, &err) && cl->loads == 1,
          "switch transaction: a verified pack is bound on the left");
    const pchie_metacognate_pack_identity *idl = pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_LEFT);
    check(pchie_metacognate_system_journal_length(&sys) == j0 + 2 && w.last_event == PCHIE_META_EV_LOAD_PACK_DONE &&
              w.last_outcome == 1,
          "switch transaction: direction then outcome (bound) are sealed");
    check(idl->loaded && idl->bits == 8 && gen != 0 && idl->generation == gen && idl->total_bytes == 8 * 16 + 2,
          "switch transaction: the left side's identity is the verified pack, without a separate load");

    /* The right side holds a pack, then a switch its adapter fails. */
    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_RIGHT, SWITCH_PACK, &err),
          "switch transaction: the right side is seated by a plain load");
    const pchie_metacognate_pack_identity before = *pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT);
    const size_t j1 = pchie_metacognate_system_journal_length(&sys);
    pchie_err_clear(&err);
    check(!pchie_metacognate_system_switch_hemisphere_pack(&sys, PCHIE_IV_RIGHT, SWITCH_PACK, &err) && cr->loads == 1 &&
              strstr(err.msg, "could not take this pack") != NULL,
          "switch transaction: the adapter's failure comes back with its own message");
    check(pchie_metacognate_system_journal_length(&sys) == j1 + 2 && w.last_event == PCHIE_META_EV_LOAD_PACK_DONE &&
              w.last_outcome == 0,
          "switch transaction: the failed outcome is sealed, so a replay can tell it from a completed switch");
    check(memcmp(&before, pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT), sizeof before) == 0,
          "switch transaction: a failed switch leaves the side's recorded identity as it was");
    pchie_metacognate_system_destroy(&sys);
    remove(SWITCH_PACK);
    remove(SWITCH_BAD_PACK);
}

/* ---- verify reuse checks content, not only size and time (code review H1, Dec 7, 2026) ----
 * A memo whose size and modification time match a file that now holds a different pack of
 * the same size must not be reused: the header's identity no longer matches, so the seat
 * streams and verifies in full and records the new pack, and a verify cache naming the old
 * pack is refused. The unchanged file is still reused. */
typedef struct {
    size_t reused;
} reuse_watch;
static void reuse_observe(void *ctx, const pchie_hash_chain *c, const pchie_chain_record *r) {
    (void)c;
    if (r->payload_len > 0 && r->payload[0] == PCHIE_META_EV_VERIFY_REUSED) ++((reuse_watch *)ctx)->reused;
}
static void test_verify_reuse_content(void) {
    pchie_err err;
    pchie_err_clear(&err);
    check(nq2_test_pack_write(REUSE_PACK, 8, 0, NULL), "verify reuse: a pack is written");
    ctx_cell cell = {{0}};
    stub_meta *sm = calloc(1, sizeof *sm);
    pchie_iv_params_defaults(&sm->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sm};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, make_ctx_interp(&ctx_ops_directed, &cell, "left"),
                                        make_ctx_interp(&ctx_ops_directed, &cell, "right"), rec, &err),
          "verify reuse: system builds");
    reuse_watch w = {0};
    sys.journal.observer = reuse_observe;
    sys.journal.observer_ctx = &w;
    pchie_metacognate_system_reuse_verification(&sys, true);
    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, REUSE_PACK, &err) && w.reused == 0,
          "verify reuse: the first seat streams and verifies");
    check(pchie_metacognate_system_load_metacognate_pack(&sys, REUSE_PACK, &err) && w.reused == 1,
          "verify reuse: an unchanged file is reused (one VERIFY_REUSED)");
    const pchie_pack_verify_memo old = *pchie_metacognate_system_verify_memo(&sys);
    check(old.mtime_ns != 0, "verify reuse: the memo keeps a modification time in nanoseconds");

    /* Replace the file with a different pack of the same size, then make the memo's stamp
     * agree with the new file, as a same-size rewrite inside one clock tick (or a restored
     * mtime) would. Only the content check stands between the memo and a wrong identity. */
    check(nq2_test_pack_write(REUSE_PACK, 8, 1, NULL), "verify reuse: the file is rewritten with a different pack of the same size");
    uint64_t sz = 0, mt = 0;
    check(pchie_pack_file_stamp(REUSE_PACK, &sz, &mt) && sz == old.file_bytes, "verify reuse: same size on disk");
    sys.verify_memo.mtime_ns = mt;
    pchie_nq2_pack *hdr = NULL;
    uint64_t new_gen = 0;
    if (pchie_nq2_open(REUSE_PACK, &hdr, &err)) {
        new_gen = pchie_nq2_generation(hdr);
        pchie_nq2_close(hdr);
    }
    check(new_gen != 0 && new_gen != old.generation, "verify reuse: the new pack has another generation hash");
    check(pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_RIGHT, REUSE_PACK, &err) && w.reused == 1,
          "verify reuse: the changed pack is streamed again, not reused");
    check(pchie_metacognate_system_hemisphere_pack(&sys, PCHIE_IV_RIGHT)->generation == new_gen,
          "verify reuse: the seat records the new pack's identity, not the memo's");

    /* A verify cache from an earlier sitting that names the old pack is refused. */
    pchie_metacognate_system sys2;
    stub_meta *sm2 = calloc(1, sizeof *sm2);
    pchie_iv_params_defaults(&sm2->geom, IMG_W, IMG_H);
    pchie_metacognate rec2 = {&stub_meta_ops, sm2};
    check(pchie_metacognate_system_init(&sys2, make_ctx_interp(&ctx_ops_directed, &cell, "left"),
                                        make_ctx_interp(&ctx_ops_directed, &cell, "right"), rec2, &err),
          "verify reuse: a second sitting builds");
    pchie_pack_verify_memo cached = old;
    cached.how = 2;
    cached.mtime_ns = mt;
    pchie_err_clear(&err);
    check(!pchie_metacognate_system_trust_verified(&sys2, &cached, &err) && strstr(err.msg, "not the pack that was verified"),
          "verify reuse: a verify cache naming the old pack is refused with a plain reason");
    pchie_metacognate_system_destroy(&sys2);
    pchie_metacognate_system_destroy(&sys);
    remove(REUSE_PACK);
}

/* ---- the verify-reuse journal holds no clock (code review M2, Dec 7, 2026) ----
 * Two sittings seat the same pack bytes with reuse on; between them the file is saved again
 * (same bytes, a new modification time). Both journals must reach the same head. */
static bool reuse_sitting_head(uint8_t head[32], pchie_err *err) {
    ctx_cell cell = {{0}};
    stub_meta *sm = calloc(1, sizeof *sm);
    pchie_iv_params_defaults(&sm->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sm};
    pchie_metacognate_system sys;
    if (!pchie_metacognate_system_init(&sys, make_ctx_interp(&ctx_ops_directed, &cell, "left"),
                                       make_ctx_interp(&ctx_ops_directed, &cell, "right"), rec, err))
        return false;
    pchie_metacognate_system_reuse_verification(&sys, true);
    const bool ok = pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_LEFT, REUSE_PACK, err) &&
                    pchie_metacognate_system_load_hemisphere_pack(&sys, PCHIE_IV_RIGHT, REUSE_PACK, err) &&
                    pchie_metacognate_system_load_metacognate_pack(&sys, REUSE_PACK, err);
    if (ok) memcpy(head, sys.journal.head, 32);
    pchie_metacognate_system_destroy(&sys);
    return ok;
}
static void test_verify_reuse_no_clock(void) {
    pchie_err err;
    pchie_err_clear(&err);
    uint8_t h1[32], h2[32];
    uint64_t sz = 0, t1 = 0, t2 = 0;
    check(nq2_test_pack_write(REUSE_PACK, 8, 0, NULL) && pchie_pack_file_stamp(REUSE_PACK, &sz, &t1) && reuse_sitting_head(h1, &err),
          "reuse journal: the first sitting seats the pack");
    /* Save the same bytes again until the file system shows a new modification time. */
    for (int tries = 0; tries < 100000; ++tries)
        if (!nq2_test_pack_write(REUSE_PACK, 8, 0, NULL) || !pchie_pack_file_stamp(REUSE_PACK, &sz, &t2) || t2 != t1) break;
    check(t2 != t1, "reuse journal: the same bytes were saved again with a new modification time");
    check(reuse_sitting_head(h2, &err), "reuse journal: the second sitting seats the pack");
    check(memcmp(h1, h2, 32) == 0, "reuse journal: both sittings reach the same journal head (no mtime is sealed)");
    remove(REUSE_PACK);
}

/* ---- live hemisphere replacement: the self persists, the journal continues ----
 * (Dec 6, 2026: the switching audit's gap 3.) The exchange is sealed first, then the
 * old interpreter is destroyed and the new one takes the slot; journal, pillars, feed
 * bindings, and counters are metacognate-side and must not notice. The incoming
 * hemisphere starts under the swap law, so its first consultation runs over a clean
 * context even though the shared cell still holds the old regime's residue; the leaky
 * control proves replacement does not launder an adapter that skips the reset. */
static void test_replace_interpreter(void) {
    pchie_err err;
    pchie_iv_params p;
    pchie_iv_params_defaults(&p, IMG_W, IMG_H);
    pchie_iv_stream left, right;
    pchie_iv_stream_init(&left, PCHIE_IV_LEFT);
    pchie_iv_stream_init(&right, PCHIE_IV_RIGHT);
    check(pchie_iv_generate(&p, &left, &right, &err), "replace: streams generated");

    ctx_cell cell = {{0}};
    pchie_rec_interpreter li = make_ctx_interp(&ctx_ops_reset, &cell, "left");
    pchie_rec_interpreter ri = make_ctx_interp(&ctx_ops_reset, &cell, "right");
    ctx_interp *cr = ri.self;
    stub_meta *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, IMG_W, IMG_H);
    pchie_metacognate rec = {&stub_meta_ops, sr};
    pchie_metacognate_system sys;
    check(pchie_metacognate_system_init(&sys, li, ri, rec, &err), "replace: system builds");
    check(pchie_metacognate_system_feed_vision(&sys, &left, &right, &err), "replace: vision fed");

    /* Refusals: an invalid replacement and a bad side change nothing at all. */
    const int d0 = g_ctx_destroyed;
    const size_t j0 = pchie_metacognate_system_journal_length(&sys);
    pchie_rec_interp_ops broken = ctx_ops_reset;
    broken.swap = NULL;
    pchie_rec_interpreter bad = {&broken, calloc(1, sizeof(ctx_interp))};
    check(!pchie_metacognate_system_replace_interpreter(&sys, PCHIE_IV_LEFT, bad, &err),
          "replace: an interpreter without swap is refused");
    free(bad.self);
    pchie_rec_interpreter stray = make_ctx_interp(&ctx_ops_reset, &cell, "stray");
    check(!pchie_metacognate_system_replace_interpreter(&sys, 2, stray, &err), "replace: a bad side is refused");
    free(stray.self);
    check(pchie_metacognate_system_journal_length(&sys) == j0 && g_ctx_destroyed == d0,
          "replace: refusals journal nothing and destroy nothing");

    /* One consultation under the old regime: residue in the cell, counters at 1. */
    pchie_buf a1;
    pchie_buf_init(&a1);
    check(pchie_metacognate_system_answer(&sys, "first?", &a1, &err), "replace: first query answered");
    check(strcmp(cell.marker, "right-context") == 0, "replace: the shared context holds the old regime's residue");

    /* The exchange: sealed first, then destroy + install. */
    pchie_rec_interpreter nli = make_ctx_interp(&ctx_ops_reset, &cell, "left2");
    ctx_interp *nl = nli.self;
    const size_t j1 = pchie_metacognate_system_journal_length(&sys);
    check(pchie_metacognate_system_replace_interpreter(&sys, PCHIE_IV_LEFT, nli, &err),
          "replace: the left hemisphere is exchanged live");
    check(g_ctx_destroyed == d0 + 1, "replace: the old interpreter was destroyed, exactly once");
    check(pchie_metacognate_system_journal_length(&sys) == j1 + 1, "replace: the exchange seals one record; the chain continues");
    check(sys.consultations[PCHIE_IV_LEFT] == 1 && sys.consultations[PCHIE_IV_RIGHT] == 1,
          "replace: consultation counters persist across the exchange");
    pchie_buf a2;
    pchie_buf_init(&a2);
    check(pchie_metacognate_system_answer(&sys, "second?", &a2, &err),
          "replace: the system answers after the exchange, without re-feeding (bindings persist)");
    check(nl->interprets == 1 && nl->found_dirty == 0,
          "replace: the incoming hemisphere starts over a clean context, old residue notwithstanding");
    check(cr->interprets == 2, "replace: the untouched hemisphere simply continues");
    pchie_buf_free(&a1);
    pchie_buf_free(&a2);
    pchie_metacognate_system_destroy(&sys);

    /* Control: an incoming adapter whose swap skips the reset is caught in its first
     * consultation after the exchange, exactly as in the swap-isolation control. */
    ctx_cell cell2 = {{0}};
    pchie_rec_interpreter li2 = make_ctx_interp(&ctx_ops_reset, &cell2, "left");
    pchie_rec_interpreter ri2 = make_ctx_interp(&ctx_ops_reset, &cell2, "right");
    stub_meta *sr2 = calloc(1, sizeof *sr2);
    pchie_iv_params_defaults(&sr2->geom, IMG_W, IMG_H);
    pchie_metacognate rec2 = {&stub_meta_ops, sr2};
    pchie_metacognate_system sys2;
    check(pchie_metacognate_system_init(&sys2, li2, ri2, rec2, &err), "replace: control system builds");
    check(pchie_metacognate_system_feed_vision(&sys2, &left, &right, &err), "replace: control vision fed");
    pchie_buf a3;
    pchie_buf_init(&a3);
    check(pchie_metacognate_system_answer(&sys2, "first?", &a3, &err), "replace: control first query answered");
    pchie_rec_interpreter lki = make_ctx_interp(&ctx_ops_leaky, &cell2, "leftL");
    ctx_interp *lk = lki.self;
    check(pchie_metacognate_system_replace_interpreter(&sys2, PCHIE_IV_LEFT, lki, &err),
          "replace: control exchange installs the leaky adapter");
    pchie_buf a4;
    pchie_buf_init(&a4);
    check(pchie_metacognate_system_answer(&sys2, "second?", &a4, &err) && lk->found_dirty == 1 &&
              strcmp(lk->last_found, "right-context") == 0,
          "replace: control proves a leaky incoming swap is caught after replacement too");
    pchie_buf_free(&a3);
    pchie_buf_free(&a4);
    pchie_metacognate_system_destroy(&sys2);

    /* The self persists: pillars attached before the exchange are still the system's
     * pillars after it, and the new hemisphere serves pillar samples and answers. */
    scenario sc;
    memset(&sc, 0, sizeof sc);
    check(scenario_build(&sc, &err), "replace: pillar scenario builds");
    pchie_buf a5;
    pchie_buf_init(&a5);
    run_full_scenario(&sc, &a5);
    pchie_pillars *pp = pchie_pillars_new();
    pchie_metacognate_system_attach_pillars(&sc.sys, pp);
    pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One", &err);
    pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "name", &err);
    pchie_rec_interpreter nri = make_interp(PCHIE_IV_RIGHT, "right2");
    stub_interp *nr = nri.self;
    const size_t j2 = pchie_metacognate_system_journal_length(&sc.sys);
    check(pchie_metacognate_system_replace_interpreter(&sc.sys, PCHIE_IV_RIGHT, nri, &err),
          "replace: the right hemisphere is exchanged under attached pillars");
    check(pchie_metacognate_system_journal_length(&sc.sys) == j2 + 1, "replace: the journal continues across the exchange");
    pchie_rec_reading rd;
    pchie_rec_reading_init(&rd);
    check(pchie_metacognate_system_sample_pillar(&sc.sys, PCHIE_IV_RIGHT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err) &&
              nr->sample_calls == 1,
          "replace: the pillars persist, and the NEW hemisphere serves their samples");
    pchie_rec_reading_free(&rd);
    pchie_buf a6;
    pchie_buf_init(&a6);
    check(pchie_metacognate_system_answer(&sc.sys, "who is on the right?", &a6, &err) &&
              strstr(pchie_buf_cstr(&a6), "reading-right2-") != NULL,
          "replace: the new interpreter is live in the query loop");
    pchie_buf_free(&a5);
    pchie_buf_free(&a6);
    pchie_pillars_free(pp);
    scenario_free(&sc);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

int main(void) {
    test_query_loop();
    test_swap_isolation();
    test_directed_switch();
    test_directed_switch_transaction();
    test_verify_reuse_content();
    test_verify_reuse_no_clock();
    test_replace_interpreter();
    test_determinism();
    test_text_feed();
    test_pillar_sampling();
    test_emotion_pillar();
    test_emotion_exception();
    test_emotion_consultation();
    test_reconstruction_signature();
    /* Review regression (Dec 5, 2026): building a reading from no feed at all must
     * refuse, not dereference a null stream (a text-only port has no vision stream). */
    {
        pchie_rec_reading r;
        pchie_rec_reading_init(&r);
        check(!pchie_rec_reading_from_feed(&r, NULL, "x"), "reading: a NULL feed is refused, not dereferenced");
        pchie_rec_reading_free(&r);
    }
    printf("[METACOGNATE] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
