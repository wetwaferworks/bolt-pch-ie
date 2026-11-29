// Parity helper (not part of the C build): full-length 7227c05 digests for the 8-seed B1 game task and the
// perfect skill suite at 4 workers, in the same format as `test_harness_eval --workers 4` (last two lines).
// Build: g++ -std=c++17 -O2 -I<src-orig>/include harness_digest_dump.cpp <build-orig>/libpchie_harness.a
//        <build-orig>/libpchie_research.a <build-orig>/libpchie_core.a -lpthread -o harness_digest_dump
#include "pchie/JoinJobDispatcher.h"
#include "pchie/harness/Eval.h"
#include "pchie/harness/GamePlug.h"
#include "pchie/harness/SkillChecks.h"
#include <cstdio>
#include <map>
using namespace pchie;
using namespace pchie::harness;
int main() {
  JoinJobDispatcher jobs(4);
  const Task t = game_task("lithokraft.maze.b1", {6, 7, 10, 17, 19, 33, 39, 65}, 400, [] { return go_explore_agent(); });
  EvalOptions o;
  o.run_id = "plug-b1";
  o.jobs = &jobs;
  const EvalLog L = run_eval(t, nullptr, o);
  std::printf("plug task b1 8 seeds: digest=%s head=%s ok=%d\n", L.digest.c_str(), L.side_head.c_str(), int(L.ok));
  std::map<std::string, std::string> key;
  for (const Task& k : skill_suite())
    for (const Sample& s : k.samples) {
      auto solver = k.solver();
      TaskState st;
      st.sample = &s;
      st.prompt = s.input;
      std::string err, seen;
      (void)solver->solve(st, [&](const std::string& p) { seen = p; return s.target; }, err);
      key[seen] = s.target;
    }
  const Generate perfect = [&key](const std::string& p) { const auto it = key.find(p); return it == key.end() ? std::string("?") : it->second; };
  const SkillReport r = run_skill_suite(perfect, &jobs, "", "skills");
  std::printf("skills perfect: digest=%s head=%s ok=%d\n", r.digest.c_str(), r.side_head.c_str(), int(r.ok));
}
