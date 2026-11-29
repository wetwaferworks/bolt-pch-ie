// Parity helper (not part of the C build): runs HeadlessMaze::run_unit over a fixed set of configurations and prints
// the actions, chain head, budget, mirror, tiptoe, loop-guard, TESLA (dev-insecure seed) and NEML tracker fields,
// in the same format as `test_maze --dump`. Build against the C++ tree:
//   g++ -std=c++17 -O2 -I<src-orig>/include maze_driver_dump.cpp <libpchie_core.a> -o maze_driver_dump
#include "pchie/HeadlessMaze.h"
#include "pchie/Fnv1a64HashChain.h"
#include "pchie/Sha256HashChain.h"
#include "pchie/ScaledPitMaze.h"
#include <cstdio>
using namespace pchie;
static void hex(const std::vector<uint8_t>& v) { for (uint8_t c : v) std::printf("%02x", c); }
static bool freeze_every3(void*, uint32_t, int, int iter) { return iter == 3; }
static int g_iters = 0;
static void iter_done(void*, uint32_t, int, int) { ++g_iters; }
static void dump(const char* name, HeadlessMaze& m, IHashChain* chain) {
  MazeResult r;
  g_iters = 0;
  const bool ok = m.run_unit("", chain, r);
  const auto asha = Sha256::hash(reinterpret_cast<const uint8_t*>(r.actions.data()), r.actions.size() * 4);
  std::printf("%s ok=%d rok=%d err=[%s] n=%zu acts=", name, int(ok), int(r.ok), r.err.c_str(), r.actions.size());
  hex(asha);
  std::printf(" bfs=%d avoid=%d exit=%d within=%d chain=%zu head=", r.bfs_length, r.bfs_length_avoiding_pits,
              int(r.reached_exit), int(r.within_oracle), r.chain_length);
  if (chain) hex(chain->head());
  std::printf("\n  nodes=%d ticks=%d exh=%d bex=%d mir=%d/%d stall=%d msha=", r.max_nodes, r.ticks_used, r.exhaust_records,
              int(r.budget_exhausted), r.mirror_allowed, r.mirror_refused, int(r.mirror_stalled));
  hex(r.mirror_log_sha);
  std::printf(" mfnv=%016llx tip=%d/%d/%d/%d loop=%d iters=%d\n", (unsigned long long)r.mirror_log_fnv, r.tiptoe_checks,
              r.tiptoe_crossings, r.tiptoe_footing_ok, r.tiptoe_footing_fail, r.loop_triggers, g_iters);
  for (const auto& l : r.loop_log) std::printf("  log %s\n", l.c_str());
  std::printf("  tesla=%d steps=%llu err=[%s] commit=", int(r.tesla_enabled), (unsigned long long)r.tesla_steps, r.tesla_err.c_str());
  hex(r.tesla_commitment);
  std::printf(" attest=%d/%d neml=%zu/%d/%d world=", int(r.attest_computed), int(r.attest_status), r.neml_events, r.neml_forks,
              r.neml_dead_ends);
  hex(r.h_world_sha);
  std::printf("\n");
}
int main() {
  const uint64_t seeds[] = {1, 2, 3, 7, 42, 99, 1000};
  for (uint64_t s : seeds) {
    Fnv1a64HashChain c; c.reset();
    HeadlessMaze m(s, 16, 16);
    m.set_stream_auth(stream_auth_dev_insecure_seed());
    char nm[32]; std::snprintf(nm, sizeof nm, "seed%llu", (unsigned long long)s);
    dump(nm, m, &c);
  }
  { Sha256HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_dev_insecure_seed()); dump("sha1", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off()); MirrorSimSideLog log;
    m.enable_mirror_sim(&log); dump("mirror1", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(MazeGrid::pit_safe_bypass()); m.set_stream_auth(stream_auth_off());
    MirrorSimSideLog log; m.enable_mirror_sim(&log); dump("bypass_mirror", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(MazeGrid::pit_safe_bypass()); m.set_stream_auth(stream_auth_off());
    m.enable_tiptoe(true); dump("bypass_tiptoe", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(MazeGrid::pit_safe_bypass()); m.set_stream_auth(stream_auth_off());
    dump("bypass_plain", m, &c); }
  for (uint64_t s : seeds) {
    Fnv1a64HashChain c; c.reset(); HeadlessMaze m(s, 16, 16); m.set_stream_auth(stream_auth_off()); m.enable_loop_guard(false);
    m.set_search_budget(4);
    char nm[32]; std::snprintf(nm, sizeof nm, "nolg_b4_%llu", (unsigned long long)s);
    dump(nm, m, &c);
    HeadlessMaze m2(s, 16, 16); m2.set_stream_auth(stream_auth_off()); m2.set_search_budget(4);
    Fnv1a64HashChain c2; c2.reset();
    std::snprintf(nm, sizeof nm, "lg_b4_%llu", (unsigned long long)s);
    dump(nm, m2, &c2);
  }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off()); m.set_node_budget(20); dump("nodes20", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off()); m.set_tick_budget(100); dump("ticks100", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off()); m.set_token_budget(10); dump("tokens10", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off()); m.set_step_budget(10); dump("steps10", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_off());
    m.set_freeze_check(freeze_every3); m.set_iter_done(iter_done); dump("freeze3", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(ScaledPitMaze::make(64)); m.set_stream_auth(stream_auth_off());
    m.enable_tiptoe(true); dump("scaled64_tiptoe", m, &c); }
  { Fnv1a64HashChain c; c.reset(); HeadlessMaze m(ScaledPitMaze::make(64)); m.set_stream_auth(stream_auth_off());
    MirrorSimSideLog log; m.enable_mirror_sim(&log); dump("scaled64_mirror", m, &c); }
  { HeadlessMaze m(1, 16, 16); m.set_stream_auth(stream_auth_dev_insecure_seed()); dump("nochain", m, nullptr); }
  return 0;
}
