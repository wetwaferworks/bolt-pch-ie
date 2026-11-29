// Parity check, not part of the C build (g++ -std=c++17 -I<ref>/include -Ic/include c/parity/minijson_diff.cpp c/build/src/core/minijson.o): the C MiniJson against the original header on random and mutated
// inputs. Compares accept/refuse, the error text, the decoded tree (numbers by bits), and the exact memory edge.
#include "pchie/MiniJson.h"
extern "C" {
#include "pchie_c/minijson.h"
}
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

using pchie::MiniJson;
static std::string dump_cpp(const MiniJson& v) {
  char b[32];
  switch (v.type) {
    case MiniJson::Type::Null: return "n";
    case MiniJson::Type::Bool: return v.boolean ? "t" : "f";
    case MiniJson::Type::Number: { uint64_t u; std::memcpy(&u, &v.number, 8); std::snprintf(b, 32, "#%016llx", (unsigned long long)u); return b; }
    case MiniJson::Type::String: return "s" + std::to_string(v.str.size()) + ":" + v.str;
    case MiniJson::Type::Array: { std::string o = "["; for (auto& c : v.arr) o += dump_cpp(c) + ","; return o + "]"; }
    default: { std::string o = "{"; for (auto& kv : v.obj) o += std::to_string(kv.first.size()) + ":" + kv.first + "=" + dump_cpp(kv.second) + ","; return o + "}"; }
  }
}
static std::string dump_c(const mj_value& v) {
  char b[32];
  switch (v.type) {
    case MJ_NULL: return "n";
    case MJ_BOOL: return v.boolean ? "t" : "f";
    case MJ_NUMBER: { uint64_t u; std::memcpy(&u, &v.number, 8); std::snprintf(b, 32, "#%016llx", (unsigned long long)u); return b; }
    case MJ_STRING: return "s" + std::to_string(v.str_len) + ":" + std::string(v.str, v.str_len);
    case MJ_ARRAY: { std::string o = "["; for (size_t k = 0; k < v.arr_len; ++k) o += dump_c(v.arr[k]) + ","; return o + "]"; }
    default: { std::string o = "{"; for (size_t k = 0; k < v.obj_len; ++k) o += std::to_string(v.obj[k].key_len) + ":" + std::string(v.obj[k].key, v.obj[k].key_len) + "=" + dump_c(v.obj[k].value) + ","; return o + "}"; }
  }
}
static std::string run_cpp(const std::string& t, size_t mem, bool dup, size_t strmax) {
  MiniJson j; std::string e; MiniJson::Limits l{}; l.max_memory_bytes = mem; l.reject_duplicate_keys = dup; l.max_string_bytes = strmax;
  return MiniJson::parse(t, j, e, l) ? "OK " + dump_cpp(j) : "ERR " + e;
}
static std::string run_c(const std::string& t, size_t mem, bool dup, size_t strmax) {
  mj_value j; const char* e = nullptr; mj_limits l = mj_limits_default(); l.max_memory_bytes = mem; l.reject_duplicate_keys = dup; l.max_string_bytes = strmax;
  std::string r = mj_parse(t.data(), t.size(), &j, &e, &l) ? "OK " + dump_c(j) : std::string("ERR ") + e;
  mj_free(&j);
  return r;
}
template <class F> static size_t edge(const std::string& t, F f) {
  size_t lo = 1, hi = size_t(64) << 20;
  while (lo < hi) { size_t mid = lo + (hi - lo) / 2; if (f(t, mid, false, 0).rfind("OK", 0) == 0) hi = mid; else lo = mid + 1; }
  return lo;
}
static std::mt19937_64 rng(20261129);
static std::string gen(int d) {
  static const char* atoms[] = {"0", "-0", "1", "-12.5e3", "1e400", "1e-400", "4.9e-324", "2.2250738585072011e-308", "0.1", "123456789012345678901234567890",
                                "true", "false", "null", "\"\"", "\"abc\"", "\"\\u00e9\\ud83d\\ude00\"", "\"\\ud800\"", "\"\\udc00x\"", "\"a\\nb\\t\\\"\\\\\\/\"",
                                "\"0123456789abcdef0123456789abcdef\"", "01", "1.", ".5", "-", "1e", "\"\\x\"", "\"\x01\""};
  int r = int(rng() % 10);
  if (d > 6 || r < 5) return atoms[rng() % (sizeof atoms / sizeof *atoms)];
  int n = int(rng() % 6);
  std::string o = r < 8 ? "[" : "{";
  for (int k = 0; k < n; ++k) {
    if (k) o += rng() % 50 ? "," : "";
    if (o[0] == '{') o += "\"k" + std::to_string(rng() % 4) + "\"" + (rng() % 50 ? ":" : "");
    o += (rng() % 8 ? "" : " \n") + gen(d + 1);
  }
  return o + (o[0] == '[' ? "]" : "}");
}
int main(int argc, char** argv) {
  const int iters = argc > 1 ? std::atoi(argv[1]) : 20000;
  long fail = 0, oks = 0;
  for (int it = 0; it < iters; ++it) {
    std::string t = gen(0);
    if (it % 3 == 0 && !t.empty()) { size_t p = rng() % t.size(); t[p] = "{}[],:\"\\0e-"[rng() % 11]; }
    if (it % 7 == 0) t = std::string(rng() % 3, ' ') + t + std::string(rng() % 3, '\t');
    const bool dup = rng() % 2;
    const size_t sm = rng() % 4 ? 0 : 1 + rng() % 24;
    std::string a = run_cpp(t, 0, dup, sm), b = run_c(t, 0, dup, sm);
    bool same = a == b;
    if (same && a.rfind("OK", 0) == 0) {
      ++oks;
      size_t ea = edge(t, run_cpp), eb = edge(t, run_c);
      if (ea != eb) { same = false; a += " edge=" + std::to_string(ea); b += " edge=" + std::to_string(eb); }
    }
    if (!same && fail++ < 10) std::printf("DIFF input=%s\n  cpp=%s\n  c  =%s\n", t.c_str(), a.c_str(), b.c_str());
  }
  std::printf("minijson parity: %d inputs, %ld parsed, %ld differ\n", iters, oks, fail);
  return fail ? 1 : 0;
}
