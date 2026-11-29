// Parity helper (not part of the C build): HeadlessMaze with rl::MazeRl over fixed flag configurations (official
// sources, poisoned oracle, null value, the fail-closed cases, L2 miss/hit/reject through a scratch store, and the
// model prior/value modes when PCHIE_MODEL loads), printed in the same format as `test_maze_rl --dump`.
//   g++ -std=c++17 -O2 -I<src-orig>/include maze_rl_dump.cpp <libpchie_core.a> -fopenmp -o maze_rl_dump
#include "pchie/HeadlessMaze.h"
#include "pchie/ModelPath.h"
#include "pchie/NemotronModel.h"
#include "pchie/Sha256.h"
#include "pchie/Sha256HashChain.h"
#include "pchie/rl/MazeL1.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
using namespace pchie;
static std::string g_dir;
static std::string hexv(const std::vector<uint8_t>& v) { return rl::to_hex(v); }
static std::string sha_actions(const std::vector<int32_t>& a) {
  std::vector<uint8_t> b;
  for (int32_t x : a) rl::append_i32_le(b, x);
  return hexv(Sha256::hash(b.data(), b.size()));
}
static void run(const char* name, uint64_t seed, rl::MazeRl& r, IModel* model) {
  HeadlessMaze m(seed);
  m.set_search_budget(16);
  m.set_rl(&r);
  Sha256HashChain ch;
  MazeResult out;
  r.begin_run();
  const bool ok = model ? m.run(*model, "", &ch, out) : m.run_unit("", &ch, out);
  r.end_run();
  std::printf("%s seed=%llu ok=%d err=[%s] n=%zu acts=%s path=%d exit=%d world=%s chain=%s\n", name,
              (unsigned long long)seed, int(ok), out.err.c_str(), out.actions.size(), sha_actions(out.actions).c_str(),
              out.path_length, int(out.reached_exit), hexv(out.h_world_sha).c_str(), hexv(ch.head()).c_str());
  const auto& s = r.st;
  std::printf("  digest=%016llx tuple=%s/%zu qbp=%s/%zu tuples=%zu dec=%llu oc=%llu fwd=%llu le=%llu ch=%llu gfc=%llu mq=%llu mh=%llu mm=%llu mr=%llu maxctx=%u last_err=[%s]\n",
              (unsigned long long)s.tree_digest, r.tuple_chain.head_hex().c_str(), r.tuple_chain.length(),
              r.qbp_chain.head_hex().c_str(), r.qbp_chain.length(), r.tuples.size(), (unsigned long long)s.decisions,
              (unsigned long long)s.oracle_calls, (unsigned long long)s.model_forwards, (unsigned long long)s.model_leaf_evals,
              (unsigned long long)s.model_cache_hits, (unsigned long long)s.gate_fail_closed, (unsigned long long)s.mem_queries,
              (unsigned long long)s.mem_hits, (unsigned long long)s.mem_misses, (unsigned long long)s.mem_rejected,
              s.max_ctx_used, r.last_err.c_str());
  if (!r.seals.empty()) std::printf("  seal0=%s sealN=%s\n", rl::to_hex(r.seals.front()).c_str(), rl::to_hex(r.seals.back()).c_str());
}
static std::string first_situation(const std::string& log) {
  std::ifstream in(log);
  std::string line;
  if (!std::getline(in, line)) return {};
  const auto p = line.find("\"situation\":\"");
  return p == std::string::npos ? std::string() : line.substr(p + 13, 64);
}
static void qbp_case(uint64_t seed, int32_t frag, const char* tag) {
  const std::string mem = g_dir + "/mem_" + tag + ".jsonl", qlog = g_dir + "/qbp_" + tag + ".jsonl",
                    tlog = g_dir + "/tuple_" + tag + ".jsonl";
  std::remove(mem.c_str());
  std::remove(qlog.c_str());
  std::remove(tlog.c_str());
  int32_t first_act = 0;
  {
    rl::FilePlanMemory store(mem, rl::MinTruth::Sim);
    rl::MazeRl r;
    r.flags.qbp = true;
    r.memory = &store;
    r.qbp_log = qlog;
    r.tuple_log = tlog;
    r.run_label = std::string("qbp-") + tag;
    run((std::string("qbp1-") + tag).c_str(), seed, r, nullptr);
    if (!r.tuples.empty()) first_act = r.tuples.front().decision;
    rl::MemoryRow row;
    if (!rl::from_hex(first_situation(qlog), row.situation_hash)) std::printf("  no situation\n");
    row.plan_fragment = {frag ? frag : first_act, 9};
    row.truth = rl::TruthState::SimVerified;
    store.set_run_live(true);
    const bool refused = !store.append_between_runs(row) && store.last_append_refused();
    store.set_run_live(false);
    const bool app = store.append_between_runs(row);
    std::printf("  append live_refused=%d ok=%d size=%zu head=%s\n", int(refused), int(app), store.size(), rl::to_hex(store.head()).c_str());
  }
  rl::FilePlanMemory store2(mem, rl::MinTruth::Sim);
  std::printf("  reload ok=%d err=[%s] size=%zu head=%s\n", int(store2.load_ok()), store2.load_err().c_str(), store2.size(),
              rl::to_hex(store2.head()).c_str());
  rl::MazeRl r2;
  r2.flags.qbp = true;
  r2.memory = &store2;
  r2.run_label = std::string("qbp-") + tag;
  run((std::string("qbp2-") + tag).c_str(), seed, r2, nullptr);
  std::printf("  store hits=%zu misses=%zu\n", store2.hit_count(), store2.miss_count());
  rl::FilePlanMemory human(mem, rl::MinTruth::Human);
  rl::MazeRl r3;
  r3.flags.qbp = true;
  r3.memory = &human;
  run((std::string("qbp3h-") + tag).c_str(), seed, r3, nullptr);
}
int main() {
  const char* td = std::getenv("TMPDIR");
  g_dir = std::string(td && *td ? td : "/tmp") + "/pchie_rl_dump/scratch/rl";
  std::system(("mkdir -p '" + g_dir + "'").c_str());
  const uint64_t seeds[] = {1, 2, 3, 7, 11};
  for (uint64_t s : seeds) {
    { rl::MazeRl r; r.force_rl_loop = true; run("force", s, r, nullptr); }
    { rl::MazeRl r; r.force_rl_loop = true; r.poison_oracle = true; run("poison", s, r, nullptr); }
    { rl::MazeRl r; r.flags.puct_value = rl::ValueSrc::Null; run("null", s, r, nullptr); }
  }
  { rl::MazeRl r; r.flags.fork_score = true; run("unwired", 1, r, nullptr); }
  { rl::MazeRl r; r.flags.qbp = true; run("qbp_nomem", 1, r, nullptr); }
  { rl::MazeRl r; r.flags.puct_prior = rl::PriorSrc::Model; run("nomodel", 1, r, nullptr); }
  qbp_case(1, 0, "hit");
  qbp_case(2, 12, "rej");
  std::string path, err;
  if (!resolve_model_path(path, err)) { std::printf("model: %s\n", err.c_str()); return 0; }
  NemotronModel m;
  if (!m.load(path, err)) { std::printf("model load: %s\n", err.c_str()); return 0; }
  m.init_cache(1024, 8);
  const uint64_t ms[] = {1, 2};
  for (uint64_t s : ms) {
    { rl::MazeRl r; r.model = &m; r.max_ctx = 1024; r.flags.puct_prior = rl::PriorSrc::Model; r.flags.puct_value = rl::ValueSrc::Model; run("m_pv", s, r, &m); }
    { rl::MazeRl r; r.model = &m; r.max_ctx = 1024; r.flags.puct_prior = rl::PriorSrc::Model; r.flags.puct_value = rl::ValueSrc::Null; run("m_p_null", s, r, &m); }
    { rl::MazeRl r; r.model = &m; r.max_ctx = 1024; r.flags.puct_value = rl::ValueSrc::Model; run("m_v", s, r, &m); }
    { rl::MazeRl r; r.model = &m; r.max_ctx = 1024; r.force_rl_loop = true; run("m_force", s, r, &m); }
  }
  { rl::MazeRl r; r.model = &m; r.flags.puct_prior = rl::PriorSrc::Model; r.max_ctx = 64; run("m_ctx64", 1, r, &m); }
  return 0;
}
