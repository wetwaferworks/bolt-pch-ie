/* Bolt PCHIE (C port) - task / solver / scorer split, transcripts and the eval side chain.
 * Port of tests/harness/{task_eval,plugs,skills}_test.cpp (same checks, same printed lines).
 * Usage: test_harness_eval [--dir PATH] [--workers N]   (--workers: compass eval, plug task and skills digests at N workers)
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/game_plug.h"
#include "pchie_c/harness.h"
#include "pchie_c/join.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char *what) {
    if (ok) ++g_pass;
    else { ++g_fail; printf("FAIL: %s\n", what); }
}
static const int kWorkerCounts[] = {1, 2, 4, 8, 12};

static bool bufeq(const pchie_buf *b, const char *s) {
    const size_t n = strlen(s);
    return b->len == n && (n == 0 || !memcmp(b->data, s, n));
}

static bool toy_model(void *ctx, const char *p, size_t n, pchie_buf *out) {
    (void)ctx;
    if (strstr(p, "opposite of north")) return pchie_buf_append_str(out, "South.");
    if (strstr(p, "opposite of east")) return pchie_buf_append_str(out, "west");
    if (strstr(p, "Which letter")) return pchie_buf_append_str(out, "B) the key");
    for (size_t i = n; i-- > 0;)
        if (!pchie_buf_append(out, &p[i], 1)) return false;
    return out->data ? true : pchie_buf_reserve(out, 1);
}
static bool north_model(void *ctx, const char *p, size_t n, pchie_buf *out) {
    (void)ctx; (void)p; (void)n;
    return pchie_buf_append_str(out, "north");
}

static pchie_solver *make_compass_solver(void *ctx) {
    (void)ctx;
    pchie_solver *parts[2] = {pchie_solver_prompt_template("Answer in one word. {input}"), pchie_solver_generate()};
    return pchie_solver_chain(parts, 2);
}

#define N_COMPASS 24
static char g_ids[N_COMPASS][8];
static pchie_sample g_compass[N_COMPASS];
static pchie_task compass_task(void) {
    for (int i = 0; i < N_COMPASS; ++i) {
        snprintf(g_ids[i], sizeof g_ids[i], "c%d", i);
        g_compass[i] = (pchie_sample){g_ids[i],
                                      (i % 2 == 0) ? "What is the opposite of north?" : "What is the opposite of east?",
                                      (i % 3 == 2) ? "north" : ((i % 2 == 0) ? "south" : "west"), 0, NULL, 0};
    }
    pchie_task t = {"compass", "1", g_compass, N_COMPASS, {make_compass_solver, NULL}, &pchie_scorer_first_word_match, 0};
    return t;
}

/* ThrowingSolver: the C++ throw becomes false + the text the C++ run logs. */
static bool throws_name(const pchie_solver *s, pchie_buf *out) { (void)s; return pchie_buf_append_str(out, "throws"); }
static bool throws_solve(pchie_solver *s, pchie_task_state *st, const pchie_generate *g, pchie_buf *err) {
    (void)s; (void)g;
    if (!strcmp(st->sample->id, "bad")) { pchie_buf_append_str(err, "exception: boom"); return false; }
    st->output.len = 0;
    pchie_buf_append_str(&st->output, "ok");
    st->completed = true;
    return true;
}
static void throws_destroy(pchie_solver *s) { free(s); }
static const pchie_solver_ops throws_ops = {throws_name, throws_solve, throws_destroy};
static pchie_solver *make_throws(void *ctx) {
    (void)ctx;
    pchie_solver *s = malloc(sizeof *s);
    if (s) s->ops = &throws_ops;
    return s;
}

static int one_eval(int w) {
    const pchie_task t = compass_task();
    const pchie_generate gen = {toy_model, NULL};
    pchie_join_dispatcher jd;
    if (!pchie_join_dispatcher_init(&jd, w)) return 1;
    const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
    pchie_eval_options o = {"compass-test", NULL, 0, &jobs};
    pchie_eval_log L;
    pchie_run_eval(&t, &gen, &o, &L);
    printf("harness eval compass: digest=%s head=%s ok=%d\n", L.digest, L.side_head, (int)L.ok);
    const int rc = L.ok ? 0 : 1;
    pchie_eval_log_free(&L);
    return rc;
}

static void test_task_eval(const char *dir) {
    {
        pchie_transcript a, b;
        pchie_transcript_init(&a);
        pchie_transcript_init(&b);
        pchie_transcript_add_str(&a, PCHIE_EV_INPUT, 0, "line \"one\"\n");
        pchie_transcript_add_str(&a, PCHIE_EV_MODEL, 1, "two");
        pchie_transcript_add_str(&b, PCHIE_EV_INPUT, 0, "line \"one\"\n");
        pchie_transcript_add_str(&b, PCHIE_EV_MODEL, 1, "two");
        char ha[65], hb[65];
        pchie_transcript_sha256(&a, ha);
        pchie_transcript_sha256(&b, hb);
        check(!strcmp(ha, hb), "transcript: same events, same hash");
        pchie_buf c;
        pchie_buf_init(&c);
        pchie_transcript_canonical(&a, &c);
        check(bufeq(&c, "input|0|line \\\"one\\\"\\n\nmodel|1|two\n"), "transcript: canonical text escapes quotes and newlines");
        pchie_transcript_add_str(&b, PCHIE_EV_NOTE, 1, "");
        pchie_transcript_sha256(&b, hb);
        check(strcmp(ha, hb) != 0, "transcript: an extra event changes the hash");
        c.len = 0;
        pchie_json_escape(&c, "\x01", 1);
        check(bufeq(&c, "\\u0001"), "transcript: control bytes are escaped");
        pchie_buf_free(&c);
        pchie_transcript_free(&a);
        pchie_transcript_free(&b);
    }
    {
        pchie_sample s = {"", "", "South", 0, NULL, 0};
        pchie_task_state st;
        pchie_task_state_init(&st, &s);
        pchie_buf_append_str(&st.output, "  south, I think");
        pchie_score sc;
        pchie_score_init(&sc);
#define SCORE(scorer) (pchie_score_free(&sc), pchie_score_init(&sc), (scorer).score(&(scorer), &st, &sc), sc.value_q16)
        check(SCORE(pchie_scorer_first_word_match) == PCHIE_FULL_SCORE, "scorer: first word match ignores case, spaces and punctuation");
        check(SCORE(pchie_scorer_exact_match) == 0, "scorer: exact match is exact");
        check(SCORE(pchie_scorer_includes) == PCHIE_FULL_SCORE, "scorer: includes finds the target");
        pchie_sample m = {"", "", "b", 0, NULL, 0};
        st.sample = &m;
        st.output.len = 0;
        pchie_buf_append_str(&st.output, "(B) the key");
        check(SCORE(pchie_scorer_choice_letter) == PCHIE_FULL_SCORE, "scorer: choice letter reads the first letter");
        st.output.len = 0;
        pchie_buf_append_str(&st.output, "123");
        check(SCORE(pchie_scorer_choice_letter) == 0, "scorer: no letter, no marks");
#undef SCORE
        pchie_score_free(&sc);
        pchie_task_state_free(&st);
    }
    {
        static const char *const choices[] = {"the lamp", "the key"};
        pchie_sample s = {"", "Which letter opens the door?", "", 0, choices, 2};
        pchie_task_state st;
        pchie_task_state_init(&st, &s);
        pchie_buf err;
        pchie_buf_init(&err);
        pchie_solver *p = pchie_solver_prompt_template("{input}\n{choices}Answer:");
        check(p->ops->solve(p, &st, NULL, &err) &&
                  bufeq(&st.prompt, "Which letter opens the door?\nA) the lamp\nB) the key\nAnswer:"),
              "solver: prompt template fills input and choices");
        pchie_solver *g = pchie_solver_generate();
        check(!g->ops->solve(g, &st, NULL, &err) && err.len > 0, "solver: generate without a model fails closed");
        pchie_solver_destroy(p);
        pchie_solver_destroy(g);
        pchie_buf_free(&err);
        pchie_task_state_free(&st);
    }
    {
        const pchie_task t = compass_task();
        const pchie_generate gen = {toy_model, NULL};
        char ref_digest[65] = "", ref_head[65] = "";
        bool same = true;
        char path[4096];
        for (size_t k = 0; k < sizeof kWorkerCounts / sizeof kWorkerCounts[0]; ++k) {
            const int w = kWorkerCounts[k];
            pchie_join_dispatcher jd;
            pchie_join_dispatcher_init(&jd, w);
            const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
            snprintf(path, sizeof path, "%s/harness_eval_w%d.jsonl", dir, w);
            remove(path);
            pchie_eval_options o = {"compass-test", path, 0, &jobs};
            pchie_eval_log L;
            pchie_run_eval(&t, &gen, &o, &L);
            char head[65];
            size_t lines = 0;
            pchie_buf err;
            pchie_buf_init(&err);
            const bool verified = pchie_side_log_verify(path, head, &lines, &err);
            pchie_buf_free(&err);
            check(L.ok && verified && !strcmp(head, L.side_head) && lines == L.side_lines,
                  "eval: side chain verifies and matches the run");
            if (!ref_digest[0]) {
                memcpy(ref_digest, L.digest, 65);
                memcpy(ref_head, L.side_head, 65);
                check(L.completed == 24 && L.errors == 0, "eval: every sample completes");
                check(L.mean_q16 == (int32_t)(((int64_t)16 * PCHIE_FULL_SCORE) / 24), "eval: mean score counts 16 of 24");
                check(L.results[0].events == 3 && L.results[0].score.value_q16 == PCHIE_FULL_SCORE,
                      "eval: sample 0 has input, model and score events");
                check(L.results[2].score.value_q16 == 0, "eval: a wrong target scores zero");
                check(bufeq(&L.solver, "chain(prompt_template,generate)") && bufeq(&L.scorer, "first_word_match"),
                      "eval: solver and scorer names are logged");
                check(lines == 1 + 24 * 3 + 24 + 1, "eval: header, events, scores and summary lines on the side chain");
            }
            same = same && !strcmp(L.digest, ref_digest) && !strcmp(L.side_head, ref_head);
            remove(path);
            pchie_eval_log_free(&L);
        }
        check(same, "eval: digest and side-chain head identical at 1/2/4/8/12 workers");
        printf("  harness eval compass: digest=%.16s head=%.16s (1/2/4/8/12 workers)\n", ref_digest, ref_head);
        pchie_eval_options o = {"compass-test", NULL, 0, NULL};
        pchie_eval_log L;
        pchie_run_eval(&t, &gen, &o, &L);
        check(L.ok && !strcmp(L.digest, ref_digest) && !strcmp(L.side_head, ref_head),
              "eval: serial run, no file, same digest and head");
        pchie_eval_log_free(&L);
        const pchie_generate north = {north_model, NULL};
        pchie_run_eval(&t, &north, &o, &L);
        check(strcmp(L.digest, ref_digest) != 0, "eval: different answers, different digest");
        pchie_eval_log_free(&L);
    }
    {
        static const pchie_sample samples[] = {{"good", "", "ok", 0, NULL, 0}, {"bad", "", "ok", 0, NULL, 0}};
        pchie_task t = {"errors", "1", samples, 2, {make_throws, NULL}, &pchie_scorer_exact_match, 0};
        pchie_join_dispatcher jd;
        pchie_join_dispatcher_init(&jd, 2);
        const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
        pchie_eval_options o = {NULL, NULL, 0, &jobs};
        pchie_eval_log L;
        pchie_run_eval(&t, NULL, &o, &L);
        check(L.ok && L.errors == 1 && L.results[0].err.len == 0 && bufeq(&L.results[1].err, "exception: boom"),
              "eval: a throwing sample is caught and logged, the rest still run");
        check(L.results[0].score.value_q16 == PCHIE_FULL_SCORE && L.results[1].score.value_q16 == 0,
              "eval: the failed sample scores zero");
        pchie_eval_log_free(&L);
        static const pchie_sample xs[] = {{"x", "", "", 0, NULL, 0}};
        pchie_task none = {"none", "1", xs, 1, {NULL, NULL}, NULL, 0};
        pchie_run_eval(&none, NULL, NULL, &L);
        check(L.errors == 1 && bufeq(&L.results[0].err, "task has no solver"), "eval: a task without a solver fails closed");
        pchie_eval_log_free(&L);
    }
}

/* ---- plugs (port of tests/harness/plugs_test.cpp) */
typedef struct { pchie_agent base; uint32_t k; } craft_agent;
static int number_after(const char *t, const char *key) {
    const char *p = strstr(t, key);
    return p ? atoi(p + strlen(key)) : 0;
}
static int facing(const char *t) {
    static const char *const n[4] = {"Facing north", "Facing east", "Facing south", "Facing west"};
    for (int i = 0; i < 4; ++i)
        if (strstr(t, n[i])) return i;
    return 1;
}
static const char *ca_name(const pchie_agent *a) { (void)a; return "craft_test"; }
static bool ca_reset(pchie_agent *a, const pchie_plug_info *i) { (void)i; ((craft_agent *)a)->k = 0; return true; }
static int ca_act(pchie_agent *a, const pchie_plug_obs *o, const char **why) {
    craft_agent *c = (craft_agent *)a;
    const char *text = o->text.data ? (const char *)o->text.data : "";
    const char *gl = o->glyphs.data ? (const char *)o->glyphs.data : "";
    const int wood = number_after(text, "Wood ");
    const bool pick = strstr(text, "pickaxe yes") != NULL;
    const int ach = number_after(text, "Achievements ");
    const bool table = ach >= 2 || pick;
    const int face = facing(text);
#define G(x, y) gl[(size_t)(((y) + 2) * 6 + ((x) + 2))]
    static const int dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    if (!table && wood >= 3) {
        if (G(dx[face], dy[face]) == '.') { *why = "place table"; return 6; }
        for (int d = 0; d < 4; ++d)
            if (G(dx[d], dy[d]) == '.') { *why = "step to open ground"; return 1 + d; }
    }
    if (table && !pick && wood >= 1) {
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                if (G(x, y) == 'B') { *why = "make pickaxe"; return 7; }
    }
    const char want = pick ? 'S' : 'T';
    for (int d = 0; d < 4; ++d)
        if (G(dx[d], dy[d]) == want) {
            if (d == face) { *why = "use"; return 5; }
            *why = "turn";
            return 1 + d;
        }
    int best = -1, bestd = 99;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            if (G(x, y) == want) {
                const int d = (x < 0 ? -x : x) + (y < 0 ? -y : y);
                if (d < bestd) {
                    bestd = d;
                    best = (y < 0 && G(0, -1) == '.') ? 0 : (x > 0 && G(1, 0) == '.') ? 1 : (y > 0 && G(0, 1) == '.') ? 2 : (x < 0 && G(-1, 0) == '.') ? 3 : -1;
                }
            }
#undef G
    if (best >= 0) { *why = "approach"; return 1 + best; }
    *why = "sweep";
    static const int order[4] = {1, 2, 3, 0};
    const int d = order[(c->k++ / 3) % 4];
    return 1 + d;
}
static void stack_destroy(pchie_agent *a) { (void)a; }
static const pchie_agent_ops craft_ops = {ca_name, ca_reset, ca_act, NULL, stack_destroy};

typedef struct { pchie_agent base; bool saw_grade; int n; uint32_t k; } peek_agent;
static const char *pk_name(const pchie_agent *a) { (void)a; return "peek"; }
static bool pk_reset(pchie_agent *a, const pchie_plug_info *i) { ((peek_agent *)a)->n = (int)i->n_actions; return true; }
static int pk_act(pchie_agent *a, const pchie_plug_obs *o, const char **why) {
    (void)why;
    peek_agent *p = (peek_agent *)a;
    const char *t = o->text.data ? (const char *)o->text.data : "";
    if (strstr(t, "progress") || strstr(t, "distance") || strstr(t, "layout")) p->saw_grade = true;
    return (int)(p->k++ % (uint32_t)p->n);
}
static const pchie_agent_ops peek_ops = {pk_name, pk_reset, pk_act, NULL, stack_destroy};

static const uint64_t kPlugSeeds[8] = {6, 7, 10, 17, 19, 33, 39, 65};

/* One 8-seed B1 game-task eval; fills digest/head, returns the log (caller frees). */
static void plug_task_eval(int w, const char *side, pchie_eval_log *L) {
    pchie_game_task gt;
    pchie_game_task_init(&gt, "lithokraft.maze.b1", kPlugSeeds, 8, 400, (pchie_agent_factory){pchie_go_explore_agent_make, NULL});
    pchie_join_dispatcher jd;
    pchie_join_dispatcher_init(&jd, w);
    const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
    pchie_eval_options o = {"plug-b1", side, 0, &jobs};
    pchie_run_eval(&gt.task, NULL, &o, L);
    pchie_game_task_free(&gt);
}

static void test_plugs(const char *dir) {
    pchie_buf err;
    pchie_buf_init(&err);
    {
        bool all = PCHIE_N_PLUGS == 4;
        for (int i = 0; i < PCHIE_N_PLUGS; ++i) {
            pchie_game *p = pchie_make_plug(pchie_plug_names[i], &err);
            all = all && p && !strcmp(p->ops->info(p)->name, pchie_plug_names[i]) && p->ops->info(p)->n_actions > 0;
            pchie_game_destroy(p);
        }
        check(all, "plugs: every registered plug builds and names itself");
        err.len = 0;
        pchie_game *nh = pchie_make_plug("nethack", &err);
        check(!nh && err.len > 0, "plugs: an unknown plug is refused");
        pchie_game *st = pchie_make_plug("litholattice.testbed.stub", &err);
        check(st->ops->info(st)->stub, "plugs: the LithoLattice testbed is marked as a stub");
        pchie_game_destroy(st);
        pchie_game *mz = pchie_make_plug("lithokraft.maze.b1", &err);
        check(mz->ops->info(mz)->n_actions == 6, "plugs: the maze speaks the research action order");
        pchie_game_destroy(mz);
    }
    {
        pchie_game *g = pchie_make_plug("lithokraft.maze.b1", &err);
        for (int si = 0; si < 2; ++si) {
            const bool sense = si == 1;
            pchie_agent *a = pchie_go_explore_agent(sense);
            pchie_transcript t1, t2;
            pchie_transcript_init(&t1);
            pchie_transcript_init(&t2);
            pchie_episode_result r1, r2;
            pchie_episode_result_init(&r1);
            pchie_episode_result_init(&r2);
            pchie_run_episode(g, a, 1, 4000, &t1, &r1);
            pchie_run_episode(g, a, 1, 4000, &t2, &r2);
            check(r1.success && r1.grade.success && r1.grade.progress == r1.grade.target && r1.grade.target == 50,
                  sense ? "plugs: Go-Explore (sensing open moves) reaches the B1 exit, 50 steps of distance closed"
                        : "plugs: Go-Explore (research walk) reaches the B1 exit, 50 steps of distance closed");
            char h1[65], h2[65];
            pchie_transcript_sha256(&t1, h1);
            pchie_transcript_sha256(&t2, h2);
            check(!strcmp(r1.actions_sha256, r2.actions_sha256) && !strcmp(h1, h2) && !strcmp(r1.final_state, r2.final_state),
                  "plugs: a maze episode replays exactly (actions, transcript, final state)");
            printf("  plug b1 seed 1 go_explore sense=%d: steps=%u failed=%u reward=%lld actions=%.16s\n", (int)sense, r1.steps, r1.failed_actions,
                   (long long)r1.reward, r1.actions_sha256);
            pchie_episode_result_free(&r1);
            pchie_episode_result_free(&r2);
            pchie_transcript_free(&t1);
            pchie_transcript_free(&t2);
            pchie_agent_destroy(a);
        }
        pchie_game_destroy(g);
    }
    {
        pchie_game *g = pchie_make_plug("lithokraft.maze.b1", &err);
        static const char *const north[1] = {"north"};
        pchie_agent *a = pchie_cycle_agent(north, 1);
        pchie_episode_result s2, s3, s6;
        pchie_episode_result_init(&s2);
        pchie_episode_result_init(&s3);
        pchie_episode_result_init(&s6);
        pchie_run_episode(g, a, 2, 1, NULL, &s2);
        pchie_run_episode(g, a, 3, 1, NULL, &s3);
        pchie_run_episode(g, a, 6, 1, NULL, &s6);
        check(!strcmp(s2.grade.note, s3.grade.note), "plugs: B1 seeds 2 and 3 are the same fallback layout");
        check(strcmp(s2.grade.note, s6.grade.note) != 0, "plugs: B1 seed 6 is a different layout");
        pchie_episode_result_free(&s2);
        pchie_episode_result_free(&s3);
        pchie_episode_result_free(&s6);
        pchie_agent_destroy(a);
        pchie_game_destroy(g);
    }
    {
        bool clean = true;
        for (int i = 0; i < PCHIE_N_PLUGS; ++i) {
            pchie_game *g = pchie_make_plug(pchie_plug_names[i], &err);
            peek_agent p = {{&peek_ops}, false, 1, 0};
            pchie_episode_result r;
            pchie_episode_result_init(&r);
            pchie_run_episode(g, &p.base, 7, 60, NULL, &r);
            pchie_episode_result_free(&r);
            clean = clean && !p.saw_grade;
            pchie_game_destroy(g);
        }
        check(clean, "plugs: no observation carries grading (progress, distance, layout)");
    }
    {
        pchie_game *g = pchie_make_plug("lithokraft.maze.stagea", &err);
        pchie_agent *a = pchie_go_explore_agent(true);
        pchie_episode_result r;
        pchie_episode_result_init(&r);
        pchie_run_episode(g, a, 64, 300, NULL, &r);
        check(r.grade.target == 470 && r.grade.progress >= 0 && r.grade.progress <= r.grade.target, "plugs: Stage A seed 64 grades against the safe distance (470)");
        check(strstr(r.grade.note, "fell") == NULL, "plugs: Go-Explore never falls in a Stage A pit it can see");
        printf("  plug stagea seed 64 go_explore: steps=%u progress=%d/%d\n", r.steps, (int)r.grade.progress, (int)r.grade.target);
        pchie_episode_result_free(&r);
        pchie_agent_destroy(a);
        pchie_game_destroy(g);
    }
    {
        pchie_game *t = pchie_make_plug("litholattice.testbed.stub", &err);
        static const char *const fwdn[1] = {"forward"};
        pchie_agent *fwd = pchie_cycle_agent(fwdn, 1);
        pchie_episode_result r;
        pchie_episode_result_init(&r);
        pchie_run_episode(t, fwd, 3, 50, NULL, &r);
        check(r.success && r.steps == 8 && r.grade.progress == 8, "plugs: testbed stub corridor (seed 3, 9 cells) is walked in 8 steps");
        pchie_game *c = pchie_make_plug("craftax_like.grid", &err);
        pchie_plug_obs o;
        pchie_plug_obs_init(&o);
        c->ops->reset(c, 5, &o);
        check(o.glyph_cols == 5 && o.glyph_rows == 5 && o.glyphs.len == 29 && o.glyphs.data[14] == '@', "plugs: Craftax-like view is 5x5 with him in the middle");
        pchie_plug_obs_free(&o);
        int wins = 0, progressed = 0;
        for (uint64_t s = 1; s <= 16; ++s) {
            craft_agent ca = {{&craft_ops}, 0};
            pchie_run_episode(c, &ca.base, s, 400, NULL, &r);
            wins += (int)r.success;
            progressed += (int)(r.grade.progress >= 1);
        }
        check(progressed >= 12, "plugs: the crafting test agent collects wood on most Craftax-like seeds");
        check(wins >= 1, "plugs: the crafting test agent finishes at least one Craftax-like seed (wood, table, pickaxe, stone)");
        printf("  plug craftax_like 16 seeds: finished=%d collected_wood=%d\n", wins, progressed);
        static const char *const flyn[1] = {"fly"};
        pchie_agent *bad = pchie_cycle_agent(flyn, 1);
        pchie_run_episode(c, bad, 1, 5, NULL, &r);
        check(r.err.len > 0 && r.steps == 0, "plugs: an action outside the list stops the episode");
        pchie_episode_result_free(&r);
        pchie_agent_destroy(bad);
        pchie_agent_destroy(fwd);
        pchie_game_destroy(c);
        pchie_game_destroy(t);
    }
    {
        char ref[65] = "", ref_head[65] = "", path[4096];
        bool same = true;
        uint32_t wins = 0, errors = 1, completed = 0;
        int32_t mean = 0;
        for (size_t k = 0; k < sizeof kWorkerCounts / sizeof kWorkerCounts[0]; ++k) {
            const int w = kWorkerCounts[k];
            snprintf(path, sizeof path, "%s/harness_plug_w%d.jsonl", dir, w);
            remove(path);
            pchie_eval_log L;
            plug_task_eval(w, path, &L);
            if (!ref[0]) {
                memcpy(ref, L.digest, 65);
                memcpy(ref_head, L.side_head, 65);
                for (size_t i = 0; i < L.n_results; ++i) wins += L.results[i].success ? 1u : 0u;
                errors = L.errors;
                completed = L.completed;
                mean = L.mean_q16;
            }
            same = same && L.ok && !strcmp(L.digest, ref) && !strcmp(L.side_head, ref_head);
            remove(path);
            pchie_eval_log_free(&L);
        }
        check(same, "plugs: 8-seed B1 game task identical at 1/2/4/8/12 workers");
        check(errors == 0 && completed == 8, "plugs: every game sample completes");
        check(wins == 8 && mean == PCHIE_FULL_SCORE, "plugs: Go-Explore finishes all 8 distinct B1 seeds within 400 steps");
        printf("  plug task b1 8 seeds: finished=%u mean_q16=%d digest=%.16s\n", wins, (int)mean, ref);
        static const uint64_t six[1] = {6};
        pchie_game_task st;
        pchie_game_task_init(&st, "lithokraft.maze.b1", six, 1, 3, (pchie_agent_factory){pchie_go_explore_agent_make, NULL});
        pchie_eval_log S;
        pchie_run_eval(&st.task, NULL, NULL, &S);
        check(S.results[0].score.value_q16 < PCHIE_FULL_SCORE / 2 + 1 && !S.results[0].success, "plugs: an unfinished episode scores at most half");
        pchie_eval_log_free(&S);
        pchie_game_task_free(&st);
    }
    pchie_buf_free(&err);
}

/* ---- skills (port of tests/harness/skills_test.cpp) */
typedef struct { char *prompt[PCHIE_SKILL_SAMPLES]; const char *target[PCHIE_SKILL_SAMPLES]; size_t n; } skill_key;
typedef struct { const char *target; pchie_buf seen; } rec_ctx;
static bool rec_gen(void *ctx, const char *p, size_t n, pchie_buf *out) {
    rec_ctx *r = ctx;
    r->seen.len = 0;
    return pchie_buf_append(&r->seen, p, n) && pchie_buf_append_str(out, r->target);
}
static const char *key_find(const skill_key *k, const char *p, size_t n) {
    for (size_t i = 0; i < k->n; ++i)
        if (strlen(k->prompt[i]) == n && !memcmp(k->prompt[i], p, n)) return k->target[i];
    return NULL;
}
static bool perfect_gen(void *ctx, const char *p, size_t n, pchie_buf *out) {
    const char *t = key_find(ctx, p, n);
    return pchie_buf_append_str(out, t ? t : "?");
}
static bool damaged_gen(void *ctx, const char *p, size_t n, pchie_buf *out) {
    if (strstr(p, "How many #")) return pchie_buf_append_str(out, "0");
    return perfect_gen(ctx, p, n, out);
}
static void skills_digest_at(int w, const skill_key *key, const char *side, pchie_skill_report *r) {
    const pchie_generate perfect = {perfect_gen, (void *)key};
    pchie_join_dispatcher jd;
    pchie_join_dispatcher_init(&jd, w);
    const pchie_dispatcher jobs = pchie_join_dispatcher_as(&jd);
    pchie_run_skill_suite(&perfect, &jobs, side, "skills", r);
}
static void build_skill_key(skill_key *key, size_t *total) {
    pchie_skill_suite *suite = malloc(sizeof *suite);
    pchie_skill_suite_init(suite);
    memset(key, 0, sizeof *key);
    *total = 0;
    for (int t = 0; t < PCHIE_SKILL_TASKS; ++t)
        for (size_t i = 0; i < suite->tasks[t].n_samples; ++i) {
            const pchie_sample *s = &suite->tasks[t].samples[i];
            pchie_solver *solver = suite->tasks[t].solver.make(suite->tasks[t].solver.ctx);
            pchie_task_state st;
            pchie_task_state_init(&st, s);
            pchie_buf_append_str(&st.prompt, s->input);
            rec_ctx rc = {s->target, {0}};
            pchie_buf_init(&rc.seen);
            const pchie_generate rg = {rec_gen, &rc};
            pchie_buf err;
            pchie_buf_init(&err);
            (void)solver->ops->solve(solver, &st, &rg, &err);
            pchie_buf_free(&err);
            const char *seen = rc.seen.data ? (const char *)rc.seen.data : "";
            const char *prev = key_find(key, seen, rc.seen.len);
            (void)prev;
            size_t j = 0;
            while (j < key->n && strcmp(key->prompt[j], seen) != 0) ++j;
            if (j == key->n) {
                key->prompt[j] = malloc(rc.seen.len + 1);
                memcpy(key->prompt[j], seen, rc.seen.len + 1);
                ++key->n;
            }
            key->target[j] = s->target; /* static storage: maze_rules literals or the suite copy below */
            ++*total;
            pchie_buf_free(&rc.seen);
            pchie_task_state_free(&st);
            pchie_solver_destroy(solver);
        }
    /* targets point into suite; keep a private copy alive for the process */
    static pchie_skill_suite keep;
    memcpy(&keep, suite, sizeof keep);
    for (size_t j = 0; j < key->n; ++j)
        for (int i = 0; i < PCHIE_SKILL_SAMPLES; ++i)
            if (key->target[j] == suite->targets[i]) key->target[j] = keep.targets[i];
    free(suite);
}
static void free_skill_key(skill_key *key) {
    for (size_t i = 0; i < key->n; ++i) free(key->prompt[i]);
}

static void test_skills(const char *dir) {
    skill_key key;
    size_t total = 0;
    build_skill_key(&key, &total);
    check(total == 12 + 12 + 9 + 6, "skills: 39 questions across four tasks");
    check(key.n == total, "skills: every prompt is distinct");
    char ref[65] = "", side[4096];
    bool same = true;
    pchie_skill_report good;
    memset(&good, 0, sizeof good);
    for (size_t k = 0; k < sizeof kWorkerCounts / sizeof kWorkerCounts[0]; ++k) {
        const int w = kWorkerCounts[k];
        snprintf(side, sizeof side, "%s/harness_skills_w%d", dir, w);
        pchie_skill_report r;
        skills_digest_at(w, &key, side, &r);
        if (!ref[0]) { memcpy(ref, r.digest, 65); good = r; pchie_buf_init(&r.err); }
        same = same && r.ok && !strcmp(r.digest, ref);
        for (size_t i = 0; i < r.n_lines; ++i) {
            char p[4200];
            snprintf(p, sizeof p, "%s.%s.jsonl", side, r.lines[i].task);
            remove(p);
        }
        pchie_skill_report_free(&r);
    }
    check(same, "skills: suite digest identical at 1/2/4/8/12 workers");
    bool full = good.n_lines == 4;
    for (size_t i = 0; i < good.n_lines; ++i) full = full && good.lines[i].mean_q16 == PCHIE_FULL_SCORE && good.lines[i].errors == 0;
    check(full, "skills: the perfect stand-in scores full marks on every task");
    const pchie_generate damaged = {damaged_gen, &key};
    pchie_skill_report bad;
    pchie_run_skill_suite(&damaged, NULL, "", "skills", &bad);
    pchie_skill_regression reg[PCHIE_SKILL_TASKS], reg2[PCHIE_SKILL_TASKS];
    const size_t nreg = pchie_skill_regressions(&good, &bad, PCHIE_FULL_SCORE / 20, reg);
    check(nreg == 1 && !strcmp(reg[0].task, "glyph_count") && reg[0].after_q16 < PCHIE_FULL_SCORE, "skills: damage to one skill shows as exactly one regression");
    check(pchie_skill_regressions(&good, &good, 0, reg2) == 0, "skills: no change, no regression");
    pchie_buf txt;
    pchie_buf_init(&txt);
    pchie_skill_report_text(&good, &txt);
    check(strstr(pchie_buf_cstr(&txt), "compass") != NULL, "skills: the report names each task");
    printf("  skills perfect: digest=%.16s; damaged glyph_count=%d/65536\n", ref, nreg == 0 ? -1 : (int)reg[0].after_q16);
    pchie_buf_free(&txt);
    pchie_skill_report_free(&bad);
    pchie_skill_report_free(&good);
    free_skill_key(&key);
}

/* --workers N: the plug-task and skills digests at N workers (thread gate). */
static int plugs_skills_at(int w) {
    pchie_eval_log L;
    plug_task_eval(w, NULL, &L);
    printf("plug task b1 8 seeds: digest=%s head=%s ok=%d\n", L.digest, L.side_head, (int)L.ok);
    int rc = L.ok ? 0 : 1;
    pchie_eval_log_free(&L);
    skill_key key;
    size_t total = 0;
    build_skill_key(&key, &total);
    pchie_skill_report r;
    skills_digest_at(w, &key, NULL, &r);
    printf("skills perfect: digest=%s head=%s ok=%d\n", r.digest, r.side_head, (int)r.ok);
    rc |= r.ok ? 0 : 1;
    pchie_skill_report_free(&r);
    free_skill_key(&key);
    return rc;
}

int main(int argc, char **argv) {
    const char *dir = ".";
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--dir") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "--workers") && i + 1 < argc) { const int w = atoi(argv[++i]); return one_eval(w) | plugs_skills_at(w); }
    }
    test_task_eval(dir);
    test_plugs(dir);
    test_skills(dir);
    printf("harness: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
