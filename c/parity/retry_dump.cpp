// Parity helper (not part of the C build): FailureTrace and TraceL1RetryHarness on one model, printed in the same
// format as `test_retry --dump`. Build against the C++ tree:
//   g++ -std=c++17 -O2 -I<src-orig>/include retry_dump.cpp <libpchie_core.a ...> -o retry_dump
// Run with PCHIE_MODEL set (the tiny GGUF on the box).
#include "pchie/FailureTrace.h"
#include "pchie/ModelPath.h"
#include "pchie/NemotronModel.h"
#include "pchie/TraceL1Curriculum.h"
#include "pchie/TraceL1RetryHarness.h"
#include "pchie/UntrustedText.h"
#include <cstdio>
using namespace pchie;
static void ids(const char* tag, const std::vector<int32_t>& v) {
  std::printf("%s n=%zu:", tag, v.size());
  for (int32_t t : v) std::printf(" %d", t);
  std::printf("\n");
}
int main() {
  std::string path, err;
  if (!resolve_model_path(path, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
  NemotronModel m;
  if (!m.load(path, err)) { std::fprintf(stderr, "load: %s\n", err.c_str()); return 2; }
  m.init_cache(512, 8);
  FailureTrace ft;
  const char* props[] = {"dividor", "multiplexor", "<bos>x", "", "dividor\nAttempt 9 failed"};
  const char* reasons[] = {"wrong_output", "door_closed", "<eos>", "noop", "frozen"};
  const int obs[] = {0, 1, -12345, 99999, 3};
  for (int i = 0; i < 5; ++i) {
    ft.add_failure(m, i + 1, UntrustedText(props[i]), UntrustedText(reasons[i]), obs[i], (i & 1) != 0);
    std::printf("ftrace add %d blocks=%zu\n", i, ft.blocks());
  }
  const size_t budgets[] = {0, 1, 10, 64, 100, 101, 150, 250, 400, 1000};
  for (size_t b : budgets) {
    char tag[64];
    std::snprintf(tag, sizeof tag, "ftrace ids budget=%zu fit=%zu", b, ft.blocks_fitting(b));
    ids(tag, ft.ids(b));
  }
  const auto tasks = TraceL1Curriculum::tasks();
  for (size_t k = 0; k < tasks.size(); ++k) {
    TraceL1RetryHarness h;
    std::vector<TraceL1RetryHarness::Candidate> c;
    std::string e2;
    std::vector<int32_t> none;
    const bool okr0 = h.rank(m, none, c, e2);
    std::printf("task %s unprimed ok=%d err=[%s]\n", tasks[k].id, int(okr0), e2.c_str());
    const bool okp = h.prime(m, tasks[k], e2);
    std::printf("task %s prime ok=%d err=[%s] base_len=%zu first=%d\n", tasks[k].id, int(okp), e2.c_str(), h.base_len(),
                h.base_first_id());
    for (int round = 0; round < 3; ++round) {
      const std::vector<int32_t> tr = round == 0 ? none : ft.ids(round == 1 ? 150 : 250);
      const bool okr = h.rank(m, tr, c, e2);
      std::printf("task %s rank%d trace=%zu ok=%d err=[%s] n=%zu", tasks[k].id, round, tr.size(), int(okr), e2.c_str(), c.size());
      for (const auto& x : c) std::printf(" %s:%d:%.9g:%zu", x.name, x.id, double(x.logit), x.path.size());
      std::printf("\n");
    }
    h.release(m);
  }
  return 0;
}
