#include "test.h"

#include <exception>

#ifdef _MSC_VER
#include <crtdbg.h>
#include <cstdlib>
#endif

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep output if a test crashes
#ifdef _MSC_VER
  // Debug-CRT assertions (e.g. an out-of-range vector index) go to stderr and end the
  // run instead of opening a dialog that blocks until someone clicks it.
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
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
