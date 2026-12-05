/* Model recombinant feeding system tests (JD's penultimate PCHIE structure, Dec 5 2026).
 * Deterministic stub interpreters and a stub recombinant prove the full query loop end to
 * end, and the independent-feed invariant: each hemisphere is fed ONLY its own spiral
 * stream through its own opaque port; each reading alone covers a proper subset of the
 * field; the full picture is reconstructed only at the recombinant, where both readings
 * meet. Journal (harness hash chain) heads must be identical across repeated runs. */
#include "pchie_c/recombinant.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[RECOMBINANT] %-72s %s\n", what, ok ? "PASS" : "FAIL");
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
    /* pillar sampling: exactly what the recombinant handed this hemisphere */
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
                                                     stub_destroy};

static pchie_rec_interpreter make_interp(int side, const char *label) {
    stub_interp *st = calloc(1, sizeof *st);
    st->expect_side = side;
    st->seen_side = -1;
    snprintf(st->label, sizeof st->label, "%s", label);
    pchie_rec_interpreter it = {&stub_interp_ops, st};
    return it;
}

/* ---- stub recombinant: composes the answer, and reconstructs the picture ---- */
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
} stub_recomb;

static size_t mark_reading(const stub_recomb *sr, const pchie_rec_reading *r, uint8_t *owner, uint8_t tag,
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
    stub_recomb *sr = self;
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
static const char *stub_recomb_name(const void *self) {
    (void)self;
    return "stub-recombinant";
}
static void stub_recomb_destroy(void *self) { free(self); }
static const pchie_rec_recomb_ops stub_recomb_ops = {stub_compose, stub_recomb_name, stub_recomb_destroy};

/* ---- reconstruction compose: rebuild the seen image from both readings' aggregates,
 * here at the recombinant and nowhere else, and measure the foveated signature ---- */
static void fill_reading(const stub_recomb *sr, const pchie_rec_reading *r, const double *aggs, double *img,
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
    stub_recomb *sr = self;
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
static const pchie_rec_recomb_ops stub_recomb_recon_ops = {stub_compose_recon, stub_recomb_name, stub_recomb_destroy};

#define IMG_W 24
#define IMG_H 18

typedef struct {
    pchie_rec_system sys;
    pchie_iv_stream left, right;
    stub_interp *li, *ri;
    stub_recomb *sr;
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
    pchie_rec_recombinant rec = {&stub_recomb_ops, sc->sr};
    return pchie_rec_system_init(&sc->sys, li, ri, rec, err);
}

static void scenario_free(scenario *sc) {
    pchie_rec_system_destroy(&sc->sys);
    pchie_iv_stream_free(&sc->left);
    pchie_iv_stream_free(&sc->right);
}

static void run_full_scenario(scenario *sc, pchie_buf *answer) {
    pchie_err err;
    check(pchie_rec_system_feed_vision(&sc->sys, &sc->left, &sc->right, &err), "scenario: vision feed accepted");
    static const uint8_t tensor_bytes[] = {1, 2, 3, 4, 5, 6, 7, 8};
    check(pchie_rec_system_feed_tensor(&sc->sys, "nanotensor", tensor_bytes, sizeof tensor_bytes, &err),
          "scenario: NanoTensor feed accepted");
    check(pchie_rec_system_answer(&sc->sys, "where is the key?", answer, &err), "scenario: query answered");
}

static void test_query_loop(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "init: system builds with stub models");

    pchie_buf answer;
    pchie_buf_init(&answer);
    check(!pchie_rec_system_answer(&sc.sys, "too early?", &answer, &err), "flow: answer before any feed is refused");
    check(!pchie_rec_system_feed_vision(&sc.sys, &sc.right, &sc.left, &err),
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
    check(sc.sr->composes == 1, "loop: recombinant composed exactly once");

    /* Independent feeds, proven at the port: each stub could only ever reach its own
     * stream (pointer identity), its own side, its own sample count. */
    check(sc.li->seen_stream == &sc.left && sc.li->seen_side == PCHIE_IV_LEFT && sc.li->seen_count == sc.left.n,
          "invariant: left hemisphere saw only the left stream, through its port");
    check(sc.ri->seen_stream == &sc.right && sc.ri->seen_side == PCHIE_IV_RIGHT && sc.ri->seen_count == sc.right.n,
          "invariant: right hemisphere saw only the right stream, through its port");
    check(sc.li->seen_stream != &sc.right && sc.ri->seen_stream != &sc.left,
          "invariant: neither hemisphere ever touched the other's stream");

    /* Subset/union at the recombinant: each reading alone is a proper subset of the
     * field; only their union, assembled by the recombinant, is the full picture. */
    const size_t npix = (size_t)IMG_W * IMG_H;
    check(!sc.sr->overlap, "invariant: the two readings are disjoint");
    check(sc.sr->left_px > 0 && sc.sr->left_px < npix, "invariant: left reading alone is a proper subset");
    check(sc.sr->right_px > 0 && sc.sr->right_px < npix, "invariant: right reading alone is a proper subset");
    check(sc.sr->union_px == npix, "invariant: full picture reconstructed at the recombinant (union = field)");

    /* Journal shape: 2 vision feeds + 1 tensor feed + query + 2x(consult,swap,reading)
     * + answer = 11 sealed records. */
    check(pchie_rec_system_journal_length(&sc.sys) == 11, "journal: 11 records sealed for feed+feed+answer");
    uint8_t head[32], zero[32] = {0};
    pchie_rec_system_journal_head(&sc.sys, head);
    check(memcmp(head, zero, 32) != 0, "journal: head is a real chain head");

    /* A second query: swap runs once per consultation, again; journal grows by 8. */
    pchie_buf answer2;
    pchie_buf_init(&answer2);
    check(pchie_rec_system_answer(&sc.sys, "and the door?", &answer2, &err), "loop: second query answered");
    check(sc.li->swaps == 2 && sc.ri->swaps == 2, "loop: swap count tracks consultations (2 each)");
    check(pchie_rec_system_journal_length(&sc.sys) == 19, "journal: second answer adds exactly 8 records");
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
    pchie_rec_system_journal_head(&a.sys, ha);
    pchie_rec_system_journal_head(&b.sys, hb);
    check(memcmp(ha, hb, 32) == 0, "determinism: journal heads identical across runs");
    char hex[65];
    pchie_hex(ha, 32, hex);
    printf("[RECOMBINANT] journal head for the reference scenario: %s\n", hex);
    pchie_buf_free(&aa);
    pchie_buf_free(&ab);
    scenario_free(&a);
    scenario_free(&b);
}

/* ---- text under the same law: split, feed, rebuild only at the recombinant ---- */
static void test_text_feed(void) {
    scenario sc;
    memset(&sc, 0, sizeof sc);
    pchie_err err;
    check(scenario_build(&sc, &err), "text: scenario builds");
    static const char msg[] = "The recombinant alone reads whole.";
    pchie_it_stream lt, rt;
    pchie_it_stream_init(&lt, PCHIE_IV_LEFT);
    pchie_it_stream_init(&rt, PCHIE_IV_RIGHT);
    check(pchie_it_split((const uint8_t *)msg, sizeof msg - 1, &lt, &rt, &err), "text: split into hemisphere streams");
    const size_t j0 = pchie_rec_system_journal_length(&sc.sys);
    check(!pchie_rec_system_feed_text(&sc.sys, &rt, &lt, &err), "text: crossed text streams are refused");
    check(pchie_rec_system_feed_text(&sc.sys, &lt, &rt, &err), "text: feed accepted");
    check(pchie_rec_system_journal_length(&sc.sys) == j0 + 2, "text: the feed seals one record per hemisphere");
    /* Each port holds only its own side's characters. */
    const pchie_it_stream *pl = pchie_rec_feed_text(sc.sys.feed[PCHIE_IV_LEFT]);
    const pchie_it_stream *pr = pchie_rec_feed_text(sc.sys.feed[PCHIE_IV_RIGHT]);
    check(pl && pl->len == lt.len && memcmp(pl->bytes, lt.bytes, lt.len) == 0,
          "text: left port holds only the left characters");
    check(pr && pr->len == rt.len && memcmp(pr->bytes, rt.bytes, rt.len) == 0,
          "text: right port holds only the right characters");
    /* The whole text exists again only through the recombinant-side rebuild. */
    pchie_buf back;
    pchie_buf_init(&back);
    check(pchie_rec_system_rebuild_text(&sc.sys, &back, &err) && back.len == sizeof msg - 1 &&
              memcmp(back.data, msg, back.len) == 0,
          "text: the full text is rebuilt only at the recombinant, byte-exact");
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
        !pchie_rec_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);

    pchie_pillars *pp = pchie_pillars_new();
    pchie_rec_system_attach_pillars(&sc.sys, pp);
    pchie_pillars_propose(pp, PCHIE_PILLAR_PERSONALITY, "name", "Little One", &err);
    pchie_pillars_accept(pp, PCHIE_PILLAR_PERSONALITY, "name", &err);
    pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "temperament", "patient", &err);
    pchie_pillars_amend(pp, PCHIE_PILLAR_PERSONALITY, "vow", "wholeness only at the recombinant", &err);

    const size_t j0 = pchie_rec_system_journal_length(&sc.sys);
    pchie_rec_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);
    o->len_after_first_sample = pchie_rec_system_journal_length(&sc.sys) - j0;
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

    pchie_rec_system_sample_pillar(&sc.sys, PCHIE_IV_LEFT, PCHIE_PILLAR_PERSONALITY, 2, &rd, &err);
    snprintf(o->second_text, sizeof o->second_text, "%s", pchie_buf_cstr(&rd.text));
    o->li_swaps_after_two = sc.li->swaps;
    pchie_rec_reading_free(&rd);

    pchie_rec_system_journal_head(&sc.sys, o->journal_head);
    o->journal_len = pchie_rec_system_journal_length(&sc.sys);
    pchie_pillars_free(pp);
    scenario_free(&sc);
}

static void test_pillar_sampling(void) {
    pillar_obs a, b;
    run_pillar_scenario(&a);
    check(a.refused_unattached, "pillars: sampling with no pillars attached is refused");
    /* (b) A recombinant-issued sample reaches the hemisphere; its interpretation returns. */
    check(a.li_sample_calls == 1, "pillars: the sample reached the left hemisphere (and only it)");
    check(strstr(a.first_text, "after-1-swaps") != NULL, "pillars: the interpretation returns, read under swap state 1");
    /* (a) Structural: the hemisphere was handed only the sample's bytes, byte-identical
     * to the recombinant's extraction, strictly less than the whole pillar. There is no
     * port or ops path from a hemisphere to the pillar itself: this is API shape. */
    check(a.li_sampled_len == a.sample2_len && a.sample2_len < a.sample_all_len,
          "pillars: the hemisphere received the sample, not the pillar (API shape)");
    check(a.sample_digest_matches, "pillars: the handed bytes are the recombinant's extraction");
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
    stub_recomb *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, W, H);
    sr->geom.band_radius = 12;
    sr->image = image;
    sr->agg_left = sli;
    sr->agg_right = sri;
    pchie_rec_recombinant rec = {&stub_recomb_recon_ops, sr};
    pchie_rec_system sys;
    check(pchie_rec_system_init(&sys, li, ri, rec, &err), "recon: system builds");
    check(pchie_rec_system_feed_vision(&sys, &left, &right, &err), "recon: vision fed");
    pchie_buf answer;
    pchie_buf_init(&answer);
    check(pchie_rec_system_answer(&sys, "what do you see?", &answer, &err), "recon: recombinant produces its picture");
    printf("[RECOMBINANT] recon errors: center=%.3f periphery=%.3f (mean abs, 0..255)\n", sr->center_err,
           sr->periph_err);
    check(sr->periph_err > 0, "recon: the periphery is genuinely blurred (aggregate error > 0)");
    check(sr->center_err < sr->periph_err, "recon: DETAIL IN THE MIDDLE, BLUR AT THE EDGES (center error < periphery)");
    check(sr->holes_left > 0 && sr->holes_right > 0,
          "recon: neither hemisphere's reading alone reconstructs the picture (holes on both sides)");
    pchie_buf_free(&answer);
    pchie_rec_system_destroy(&sys);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

/* ---- P5 swap isolation: the contract expectation, pinned ----
 * The adapter contract (recombinant.h) now carries an explicit duty: swap() resets the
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
} ctx_interp;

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
static void ctx_destroy(void *self) { free(self); /* the shared cell is the test's, not the stub's */ }
static const pchie_rec_interp_ops ctx_ops_reset = {ctx_swap_reset, ctx_interpret, NULL, ctx_name, ctx_destroy};
static const pchie_rec_interp_ops ctx_ops_leaky = {ctx_swap_leaky, ctx_interpret, NULL, ctx_name, ctx_destroy};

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
    stub_recomb *sr = calloc(1, sizeof *sr);
    pchie_iv_params_defaults(&sr->geom, IMG_W, IMG_H);
    pchie_rec_recombinant rec = {&stub_recomb_ops, sr};
    pchie_rec_system sys;
    check(pchie_rec_system_init(&sys, li, ri, rec, &err), "swap isolation: system builds over a shared context");
    check(pchie_rec_system_feed_vision(&sys, &left, &right, &err), "swap isolation: vision fed");
    pchie_buf a1, a2;
    pchie_buf_init(&a1);
    pchie_buf_init(&a2);
    check(pchie_rec_system_answer(&sys, "first?", &a1, &err), "swap isolation: first query answered");
    check(cl->interprets == 1 && cr->interprets == 1 && cl->found_dirty == 0 && cr->found_dirty == 0,
          "swap isolation: each hemisphere interpreted over a clean context (shared cell)");
    check(strcmp(cell.marker, "right-context") == 0,
          "swap isolation: residue really is left behind (the right side's), so a missing reset would show");
    check(pchie_rec_system_answer(&sys, "second?", &a2, &err), "swap isolation: second query answered");
    check(cl->swaps == 2 && cr->swaps == 2 && cl->found_dirty == 0 && cr->found_dirty == 0,
          "swap isolation: no stale context survives into the next consultation either");
    pchie_buf_free(&a1);
    pchie_buf_free(&a2);
    pchie_rec_system_destroy(&sys);

    /* Control: the same flow with a swap that does NOT reset provably leaks, which is
     * what makes the checks above a test rather than a hope. */
    ctx_cell cell2 = {{0}};
    ctx_interp *bl = calloc(1, sizeof *bl), *br = calloc(1, sizeof *br);
    bl->cell = &cell2;
    br->cell = &cell2;
    snprintf(bl->label, sizeof bl->label, "left");
    snprintf(br->label, sizeof br->label, "right");
    pchie_rec_interpreter bli = {&ctx_ops_leaky, bl}, bri = {&ctx_ops_leaky, br};
    stub_recomb *sr2 = calloc(1, sizeof *sr2);
    pchie_iv_params_defaults(&sr2->geom, IMG_W, IMG_H);
    pchie_rec_recombinant rec2 = {&stub_recomb_ops, sr2};
    pchie_rec_system sys2;
    check(pchie_rec_system_init(&sys2, bli, bri, rec2, &err), "swap isolation: control system builds");
    check(pchie_rec_system_feed_vision(&sys2, &left, &right, &err), "swap isolation: control vision fed");
    pchie_buf a3;
    pchie_buf_init(&a3);
    check(pchie_rec_system_answer(&sys2, "first?", &a3, &err), "swap isolation: control query answered");
    check(br->found_dirty == 1 && strcmp(br->last_found, "left-context") == 0,
          "swap isolation: control proves the leak is real when swap skips the reset");
    pchie_buf_free(&a3);
    pchie_rec_system_destroy(&sys2);
    pchie_iv_stream_free(&left);
    pchie_iv_stream_free(&right);
}

int main(void) {
    test_query_loop();
    test_swap_isolation();
    test_determinism();
    test_text_feed();
    test_pillar_sampling();
    test_reconstruction_signature();
    /* Review regression (Dec 5, 2026): building a reading from no feed at all must
     * refuse, not dereference a null stream (a text-only port has no vision stream). */
    {
        pchie_rec_reading r;
        pchie_rec_reading_init(&r);
        check(!pchie_rec_reading_from_feed(&r, NULL, "x"), "reading: a NULL feed is refused, not dereferenced");
        pchie_rec_reading_free(&r);
    }
    printf("[RECOMBINANT] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
