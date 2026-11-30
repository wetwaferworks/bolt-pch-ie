/* The maze B1 fixture shared by the ported HTN tests (get key A, open door A, go to exit). */
#ifndef PCHIE_TEST_HTN_FIXTURE_H
#define PCHIE_TEST_HTN_FIXTURE_H
#include "pchie_c/htn.h"
enum { kMission = 1, kGetKeyA = 2, kOpenDoorA = 3, kGoToExit = 4, kGoToKeyA = 5, kPickUpKeyA = 6, kGoToDoorA = 7,
       kUseKeyA = 8, kMethodMission = 10, kMethodGetKeyA = 11, kMethodOpenDoorA = 12 };
static inline pchie_htn_task_desc T(uint32_t id, const char *name, bool prim) {
    pchie_htn_task_desc t = {id, name, prim, NULL, 0, NULL, 0};
    return t;
}
static inline pchie_htn_method_desc M(uint32_t id, const char *name, uint32_t head, const uint32_t *subs, size_t n) {
    pchie_htn_method_desc m = {id, name, head, subs, n, NULL, 0, NULL, 0, 0};
    return m;
}
static inline bool add_t(pchie_htn_domain *d, pchie_htn_task_desc t) { return pchie_htn_add_task(d, &t); }
static inline bool add_m(pchie_htn_domain *d, pchie_htn_method_desc m) { return pchie_htn_add_method(d, &m); }
static inline bool fill_maze_fixture(pchie_htn_domain *d) {
    static const uint32_t s_mission[3] = {kGetKeyA, kOpenDoorA, kGoToExit}, s_get[2] = {kGoToKeyA, kPickUpKeyA},
                          s_open[2] = {kGoToDoorA, kUseKeyA};
    bool ok = true;
    ok = ok && add_t(d, T(kMission, "Mission", false));
    ok = ok && add_t(d, T(kGetKeyA, "GetKeyA", false));
    ok = ok && add_t(d, T(kOpenDoorA, "OpenDoorA", false));
    ok = ok && add_t(d, T(kGoToExit, "GoToExit", true));
    ok = ok && add_t(d, T(kGoToKeyA, "GoToKeyA", true));
    ok = ok && add_t(d, T(kPickUpKeyA, "PickUpKeyA", true));
    ok = ok && add_t(d, T(kGoToDoorA, "GoToDoorA", true));
    ok = ok && add_t(d, T(kUseKeyA, "UseKeyA", true));
    ok = ok && add_m(d, M(kMethodMission, "ClearMaze", kMission, s_mission, 3));
    ok = ok && add_m(d, M(kMethodGetKeyA, "FetchKeyA", kGetKeyA, s_get, 2));
    ok = ok && add_m(d, M(kMethodOpenDoorA, "UnlockDoorA", kOpenDoorA, s_open, 2));
    return ok;
}
#endif
