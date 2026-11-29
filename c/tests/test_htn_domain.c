/* Port of pchie_htn_domain_test.cpp: HtnDomain fixture decomposition. HtnTask/HtnMethod value checks read the
 * registered copies (the C API has no free-standing task/method objects). */
#include "test_htn_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[HTN-DOMAIN] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; fflush(stdout); }
static void test_task_method_values(void) {
    pchie_htn_domain d; pchie_htn_domain_init(&d);
    add_t(&d, T(kGoToExit, "GoToExit", true)); add_t(&d, T(kMission, "Mission", false));
    add_t(&d, T(kGetKeyA, "GetKeyA", false)); add_t(&d, T(kOpenDoorA, "OpenDoorA", false));
    const pchie_htn_task *t = pchie_htn_find_task(&d, kGoToExit);
    check(t->id == kGoToExit && strcmp(t->name, "GoToExit") == 0 && t->primitive, "HtnTask stores id, name, primitive");
    check(pchie_htn_find_task(&d, kMission)->primitive == false, "compound HtnTask is not primitive");
    static const uint32_t subs[3] = {kGetKeyA, kOpenDoorA, kGoToExit};
    add_m(&d, M(kMethodMission, "ClearMaze", kMission, subs, 3));
    const pchie_htn_method **ms; const size_t k = pchie_htn_methods_for(&d, kMission, &ms);
    const pchie_htn_method *m = k ? ms[0] : NULL;
    check(m && m->id == kMethodMission && m->head_task_id == kMission && m->n_subtasks == 3, "HtnMethod stores id, head, ordered subtask ids");
    check(m && m->subtask_ids[0] == kGetKeyA && m->subtask_ids[1] == kOpenDoorA && m->subtask_ids[2] == kGoToExit, "HtnMethod subtask order is registration order");
    free((void *)ms); pchie_htn_domain_free(&d);
}
static void test_domain_register_and_lookup(void) {
    pchie_htn_domain d; pchie_htn_domain_init(&d);
    check(fill_maze_fixture(&d), "maze fixture add_task/add_method all succeed");
    check(add_t(&d, T(kMission, "MissionDup", false)) == false, "duplicate task id is rejected");
    static const uint32_t s[1] = {kGoToExit};
    check(add_m(&d, M(kMethodMission, "Dup", kMission, s, 1)) == false, "duplicate method id is rejected");
    const pchie_htn_task *t = pchie_htn_find_task(&d, kGetKeyA);
    check(t && strcmp(t->name, "GetKeyA") == 0 && t->primitive == false, "find_task(GetKeyA) succeeds");
    check(pchie_htn_find_task(&d, 99) == NULL, "find_task unknown id returns nullptr");
    pchie_htn_domain_free(&d);
}
static void test_methods_for_deterministic(void) {
    pchie_htn_domain d; pchie_htn_domain_init(&d);
    check(add_t(&d, T(kMission, "Mission", false)), "register Mission");
    check(add_t(&d, T(kGoToExit, "GoToExit", true)), "register GoToExit");
    check(add_t(&d, T(kGoToKeyA, "GoToKeyA", true)), "register GoToKeyA");
    static const uint32_t a[1] = {kGoToExit}, b[1] = {kGoToKeyA};
    check(add_m(&d, M(20, "Late", kMission, a, 1)), "add method id 20 first");
    check(add_m(&d, M(15, "Early", kMission, b, 1)), "add method id 15 second");
    const pchie_htn_method **ms; const size_t k = pchie_htn_methods_for(&d, kMission, &ms);
    check(k == 2 && ms[0] && ms[1] && ms[0]->id == 15 && ms[1]->id == 20, "methods_for returns methods sorted by method id");
    free((void *)ms); pchie_htn_domain_free(&d);
}
static void test_expand_once_and_decompose(void) {
    pchie_htn_domain d; pchie_htn_domain_init(&d);
    check(fill_maze_fixture(&d), "fixture ready for decompose");
    pchie_htn_err err; pchie_htn_err_init(&err);
    pchie_htn_plan p = {0}, plan = {0}, plan2 = {0};
    pchie_htn_expand_once(&d, kGoToExit, &p, &err);
    check(pchie_htn_err_empty(&err) && p.n == 1 && p.v[0]->id == kGoToExit, "expand_once(primitive) returns that task");
    pchie_htn_expand_once(&d, kGetKeyA, &p, &err);
    check(pchie_htn_err_empty(&err) && p.n == 2 && p.v[0]->id == kGoToKeyA && p.v[1]->id == kPickUpKeyA, "expand_once(GetKeyA) => GoToKeyA, PickUpKeyA (lowest method id)");
    pchie_htn_expand_once(&d, kMission, &p, &err);
    check(pchie_htn_err_empty(&err) && p.n == 3 && p.v[0]->id == kGetKeyA && p.v[1]->id == kOpenDoorA && p.v[2]->id == kGoToExit, "expand_once(Mission) => GetKeyA, OpenDoorA, GoToExit");
    pchie_htn_decompose(&d, kMission, &plan, &err);
    const uint32_t want[5] = {kGoToKeyA, kPickUpKeyA, kGoToDoorA, kUseKeyA, kGoToExit};
    bool ids_ok = pchie_htn_err_empty(&err) && plan.n == 5;
    for (size_t i = 0; i < 5 && ids_ok; ++i) ids_ok = plan.v[i]->id == want[i] && plan.v[i]->primitive;
    check(ids_ok, "decompose(Mission) => GoToKeyA, PickUpKeyA, GoToDoorA, UseKeyA, GoToExit");
    pchie_htn_err err2; pchie_htn_err_init(&err2);
    pchie_htn_decompose(&d, kMission, &plan2, &err2);
    check(pchie_htn_err_empty(&err2) && pchie_htn_plan_equal(&plan2, &plan), "decompose is deterministic (same domain, same goal)");
    pchie_htn_plan_free(&p); pchie_htn_plan_free(&plan); pchie_htn_plan_free(&plan2);
    pchie_htn_err_free(&err); pchie_htn_err_free(&err2); pchie_htn_domain_free(&d);
}
static void test_decompose_failures(void) {
    pchie_htn_domain d; pchie_htn_domain_init(&d);
    (void)add_t(&d, T(kMission, "Mission", false));
    pchie_htn_err err, erru; pchie_htn_err_init(&err); pchie_htn_err_init(&erru);
    pchie_htn_plan none = {0}, unk = {0};
    pchie_htn_decompose(&d, kMission, &none, &err);
    check(none.n == 0 && !pchie_htn_err_empty(&err), "decompose of compound with no method fails cleanly");
    pchie_htn_decompose(&d, 99, &unk, &erru);
    check(unk.n == 0 && !pchie_htn_err_empty(&erru), "decompose of unknown task fails cleanly");
    pchie_htn_plan_free(&none); pchie_htn_plan_free(&unk); pchie_htn_err_free(&err); pchie_htn_err_free(&erru); pchie_htn_domain_free(&d);
}
int main(void) {
    printf("[PCH] HtnDomain fixture decomposition tests\n");
    test_task_method_values();
    test_domain_register_and_lookup();
    test_methods_for_deterministic();
    test_expand_once_and_decompose();
    test_decompose_failures();
    printf("[PCH] HtnDomain %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
