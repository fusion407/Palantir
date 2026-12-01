#include "test.h"

#include <exception>

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep output if a test crashes
  int prev = 0;
  for (auto& c : ptest::registry()) {
    std::printf("run  %s\n", c.name);
    try { c.fn(); } catch (const std::exception& e) { std::printf("  EXCEPTION %s\n", e.what()); ++ptest::failures(); }
    const int now = ptest::failures();
    std::printf("%s %s\n", now == prev ? "ok  " : "FAIL", c.name);
    prev = now;
  }
  std::printf("\n%zu tests, %d failed checks\n", ptest::registry().size(), ptest::failures());
  return ptest::failures() ? 1 : 0;
}
