/* Port of pchie_search_rules_test.cpp: Archie's search rulings (leaf value, terminal stops, FPU / prior
 * temperature / c_puct, virtual loss, per-node seed uses) and the pinned host-math bits. No model needed. */
#include "pchie_c/search.h"
#include "pchie_c/g4_kernels.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[RULES] %-60s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; }
#define Q20 PCHIE_PUCT_Q20
#define E(t, p) pchie_puct_edge_make((t), (p))
static void expand1(pchie_puct_search *S, uint32_t node, pchie_puct_edge a) { pchie_puct_expand(S, node, &a, 1); }
static void expand2(pchie_puct_search *S, uint32_t node, pchie_puct_edge a, pchie_puct_edge b) {
    pchie_puct_edge e[2] = {a, b}; pchie_puct_expand(S, node, e, 2);
}

static void ruling1_2(void) {
    bool ln_ok = true;
    const double xs[] = {1e-9, 0.1, 0.5, 1.0, 2.0, 3.14159, 1000.0, 262144.0};
    for (int i = 0; i < 8; ++i) ln_ok = ln_ok && fabs(pchie_det_ln(xs[i]) - log(xs[i])) < 1e-12 * (1.0 + fabs(log(xs[i])));
    check(ln_ok, "DetLog::Ln matches std::log to 1e-12");
    const float lg[4] = {2.0f, 1.0f, 0.0f, -1.0f};
    pchie_logit_stats st; pchie_logit_stats_init(&st, lg, 4);
    double z = 0; for (int i = 0; i < 4; ++i) z += exp((double)lg[i] - 2.0);
    check(fabs(pchie_logit_stats_log_prob(&st, 0) - (-log(z))) < 1e-6, "LogitStats::LogProb is log-softmax");
    double h = 0; for (int i = 0; i < 4; ++i) { const double p = exp((double)lg[i] - 2.0) / z; h -= p * log(p); }
    check(fabs(st.entropy - h) < 1e-6, "LogitStats::Entropy matches -sum p ln p");
    pchie_leaf_context a = pchie_leaf_context_default(); a.depth = 4; a.sum_log_prob = -2.0; a.entropy = 1.0;
    const double want = 1.0 / (1.0 + exp(-(-2.0 / pow(4.0, 0.7) - 0.1)));
    check(fabs(pchie_leaf_eval(0.7, 0.1, &a) - want) < 1e-6, "EvalLeaf = sigmoid(sumlp / L^alpha - beta H)");
    pchie_leaf_context b = a; b.gate_pass = false;
    check(pchie_leaf_eval(0.7, 0.1, &b) == 0.0, "EvalLeaf gate G = 0 gives 0");
    pchie_leaf_context c = a; c.entropy = 3.0;
    check(pchie_leaf_eval(0.7, 0.1, &c) < pchie_leaf_eval(0.7, 0.1, &a), "higher entropy lowers the value");
    const int32_t toks[4] = {106, 1, -1, 106};
    pchie_terminal_policy tp; pchie_terminal_policy_init(&tp, toks, 4);
    check(pchie_terminal_policy_is_terminal(&tp, 1) && pchie_terminal_policy_is_terminal(&tp, 106) && !pchie_terminal_policy_is_terminal(&tp, 2) && tp.n == 2,
          "terminal policy: stop set, negatives dropped");
    pchie_terminal_policy_free(&tp);
    pchie_puct_search S; pchie_puct_init(&S); pchie_puct_reset(&S);
    expand1(&S, 0, E(1, Q20 - 1));
    pchie_puct_pick p, q; pchie_puct_pick_init(&p); pchie_puct_pick_init(&q);
    pchie_puct_select(&S, &p, NULL);
    pchie_puct_mark_terminal(&S, p.leaf, Q20 / 2); pchie_puct_backup(&S, &p, Q20 / 2);
    const size_t n0 = S.n_nodes;
    const bool got = pchie_puct_select(&S, &q, NULL);
    check(got && q.terminal && q.leaf == p.leaf && S.n_nodes == n0, "re-hit of a terminal node does not expand");
    pchie_puct_backup(&S, &q, S.nodes[q.leaf].value_q20);
    check(S.nodes[p.leaf].n == 2 && S.nodes[0].vl == 0, "terminal value backed up at once");
    pchie_puct_pick_free(&p); pchie_puct_pick_free(&q); pchie_puct_free(&S);
}

static uint64_t bits_of(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static void pin_math(bool print) {
    const double xs[] = {1e-9, 0.1, 0.5, 1.0, 2.0, 3.14159, 1000.0, 262144.0};
    static const uint64_t want[] = {
        0xC034B927F32BFFB8ULL,0xC0026BB1BBB55515ULL,0xBFE62E42FEFA39EFULL,0x0000000000000000ULL,0x3FE62E42FEFA39EFULL,0x3FF250CF662ABF9AULL,0x401BA18A998FFFA0ULL,0x4028F40B5ED9812DULL,0x3F35FA3DB7114E2BULL,0x3FD136561ABDF00AULL,0x3FE0000000000000ULL,0x3FE3EB2FD371BE79ULL,0x3FEE7B7CBCF0EBF0ULL,0x3FF9FDF8C0000000ULL,0x40051CB440000000ULL,0x402A73EC00000000ULL,0x3E21B48660000000ULL,0x3FD78B5640000000ULL,0x3FF0000000000000ULL,0x4001CDE860000000ULL,0x40D5829DC0000000ULL};
    uint64_t got[32]; int k = 0;
    for (int i = 0; i < 8; ++i) got[k++] = bits_of(pchie_det_ln(xs[i]));
    const double sg[] = {-8.0, -1.0, 0.0, 0.5, 3.0};
    for (int i = 0; i < 5; ++i) got[k++] = bits_of(pchie_det_sigmoid(sg[i]));
    const double pw[] = {2.0, 4.0, 40.0};
    for (int i = 0; i < 3; ++i) got[k++] = bits_of(pchie_det_pow(pw[i], 0.7));
    const float ex[] = {-20.0f, -1.0f, 0.0f, 0.8f, 10.0f};
    for (int i = 0; i < 5; ++i) got[k++] = bits_of((double)pchie_exp_det(ex[i]));
    if (print) { for (int i = 0; i < k; ++i) printf("0x%016llXULL,", (unsigned long long)got[i]); printf("\n"); return; }
    bool ok = sizeof(want) / sizeof(want[0]) == (size_t)k;
    for (int i = 0; ok && i < k; ++i) ok = got[i] == want[i];
    check(ok, "Ln / Sigmoid / Pow / exp bit outputs pinned");
}

static void ruling3(void) {
    check(pchie_fpu_value(11, 50, Q20 / 2, 0) == Q20 / 2, "FPU with no visited children = V(s)");
    const int64_t want = Q20 / 2 - (int64_t)((11ull * (Q20 / 2)) / 50);
    check(pchie_fpu_value(11, 50, Q20 / 2, Q20 / 4) == want, "FPU = V - c_fpu * sqrt(sum P visited)");
    const pchie_search_config c = pchie_search_config_default();
    check(c.prior_temp == 1.25f && c.c_puct_num * 2 >= c.c_puct_den * 3 && c.c_puct_num <= c.c_puct_den * 2 &&
          c.c_fpu_num * 5 >= c.c_fpu_den && c.c_fpu_num * 4 <= c.c_fpu_den, "config inside Archie ranges (tau 1.25, c_puct 1.5-2, c_fpu 0.2-0.25)");
    pchie_puct_search S; pchie_puct_init(&S); pchie_puct_reset(&S);
    expand2(&S, 0, E(1, (uint32_t)(Q20 * 0.9)), E(2, (uint32_t)(Q20 * 0.04)));
    S.nodes[0].value_q20 = (uint32_t)(Q20 * 0.7);
    bool sib = false;
    for (int i = 0; i < 64 && !sib; ++i) {
        pchie_puct_pick p; pchie_puct_pick_init(&p); pchie_puct_select(&S, &p, NULL); sib = p.token == 2 && p.parent == 0;
        expand1(&S, p.leaf, E(7, Q20 - 1)); pchie_puct_backup(&S, &p, (uint32_t)(Q20 * 0.7)); pchie_puct_pick_free(&p);
    }
    check(sib, "batch-1 search leaves the top-1 line within 64 picks (P 0.9 vs 0.04)");
    pchie_puct_free(&S);
}

static void ruling4(void) {
    const int64_t W = Q20;
    check(pchie_vloss_effective_q(W, 3 * (Q20 / 4), 1, 0) == 3 * (Q20 / 4), "no in-flight visits: Q_eff = W / N");
    check(pchie_vloss_effective_q(W, 3 * (Q20 / 4), 1, 1) == (3 * (int64_t)(Q20 / 4) - (int64_t)Q20) / 2, "Q_eff = (W - v N_virt) / (N + N_virt)");
    check(pchie_vloss_effective_q(W, 0, 0, 0) == 0, "empty edge: Q_eff = 0");
    pchie_puct_search S; pchie_puct_init(&S); pchie_puct_reset(&S);
    expand2(&S, 0, E(1, Q20 / 2), E(2, Q20 / 2 - 1));
    pchie_puct_pick a, b; pchie_puct_pick_init(&a); pchie_puct_pick_init(&b);
    pchie_puct_select(&S, &a, NULL); pchie_puct_select(&S, &b, NULL);
    check(a.leaf != b.leaf && a.token != b.token, "virtual loss deflects co-batched picks");
    pchie_puct_pick_free(&a); pchie_puct_pick_free(&b); pchie_puct_free(&S);
}

static void ruling5(void) {
    check(pchie_splitmix64(0) == 0xE220A8397B1DCDAFULL, "splitmix64(0) reference value");
    check(pchie_node_seed_child(7, 3, 2) == pchie_splitmix64(7ull ^ 3ull ^ 2ull), "child seed = splitmix64(parent ^ token ^ depth)");
    pchie_puct_search S; pchie_puct_init(&S); pchie_puct_reset(&S); S.nodes[0].seed = 99;
    expand1(&S, 0, E(5, Q20 - 1)); pchie_puct_pick p; pchie_puct_pick_init(&p); pchie_puct_select(&S, &p, NULL);
    check(S.nodes[p.leaf].seed == pchie_node_seed_child(99, 5, 1), "select stamps the tree-coordinate seed");
    pchie_puct_pick_free(&p); pchie_puct_free(&S);
    const float lg[5] = {1.0f, 3.0f, 3.0f, 3.0f, 0.0f};
    pchie_puct_edge a[5], b[5], c[5];
    const size_t na = pchie_puct_priors_from_logits(lg, 5, 2, 1.25f, 11, a);
    pchie_puct_priors_from_logits(lg, 5, 2, 1.25f, 11, b);
    const bool same = na == 2 && a[0].token == b[0].token && a[1].token == b[1].token;
    bool seeded = false;
    for (uint64_t sd = 0; sd < 64 && !seeded; ++sd) { pchie_puct_priors_from_logits(lg, 5, 2, 1.25f, sd, c); seeded = c[0].token != a[0].token || c[1].token != a[1].token; }
    check(same && seeded, "exact logit ties break by node seed, reproducibly");
    pchie_puct_edge e[2] = {E(1, Q20 / 2), E(2, Q20 / 2)}, e2[2], e3[2], e4[2];
    memcpy(e2, e, sizeof e); memcpy(e3, e, sizeof e); memcpy(e4, e, sizeof e);
    pchie_root_noise_apply(0, 4, e2, 2, 5); pchie_root_noise_apply(1, 4, e3, 2, 5); pchie_root_noise_apply(1, 4, e4, 2, 5);
    check(e2[0].prior_q20 == e[0].prior_q20 && e3[0].prior_q20 != e[0].prior_q20 && e3[0].prior_q20 == e4[0].prior_q20, "root noise: off at eps 0, deterministic at eps > 0");
    pchie_puct_search T; pchie_puct_init(&T); pchie_puct_reset(&T); T.nodes[0].seed = 1;
    expand2(&T, 0, E(1, Q20 / 2), E(2, Q20 / 2));
    for (int i = 0; i < 6; ++i) {
        pchie_puct_pick q; pchie_puct_pick_init(&q); pchie_puct_select(&T, &q, NULL); expand1(&T, q.leaf, E(9, Q20 - 1));
        pchie_puct_backup(&T, &q, q.token == 1 ? Q20 - 1 : 0); pchie_puct_pick_free(&q);
    }
    const int g0 = pchie_commit_select(0.0, &T, 0), g1 = pchie_commit_select(1.0, &T, 0), g2 = pchie_commit_select(1.0, &T, 0);
    check(g0 >= 0 && T.nodes[T.nodes[0].edges[g0].child].n >= T.nodes[T.nodes[0].edges[1 - g0].child].n && g1 == g2 && g1 >= 0, "commit: T = 0 most visited, T > 0 seeded and reproducible");
    pchie_puct_free(&T);
}

int main(int argc, char **argv) {
    (void)argv;
    if (argc > 1) { pin_math(true); return 0; }
    pin_math(false);
    ruling3();
    ruling4();
    ruling5();
    ruling1_2();
    printf("[PCHIE GATE] search rules: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
