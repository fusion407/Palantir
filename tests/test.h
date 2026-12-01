// Tiny self-registering test harness (no external dependency).
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace ptest {
struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& registry() { static std::vector<Case> r; return r; }
inline int& failures() { static int f = 0; return f; }
struct Reg { Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); } };
}  // namespace ptest

#define PT_CAT2(a, b) a##b
#define PT_CAT(a, b) PT_CAT2(a, b)
#define TEST(name)                                                         \
  static void name();                                                      \
  static ptest::Reg PT_CAT(reg_, name)(#name, name);                       \
  static void name()
#define CHECK(cond)                                                                       \
  do {                                                                                    \
    if (!(cond)) {                                                                        \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
      ++ptest::failures();                                                                \
    }                                                                                     \
  } while (0)
