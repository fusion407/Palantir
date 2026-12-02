// Crash handler. When Palantir crashes (access violation, stack overflow, an
// uncaught C++ exception, abort, a pure virtual call, a bad CRT argument) it:
//   1. prints "[crash] ..." (so it lands in the log file),
//   2. writes a minidump to <dumpDir>/palantir-<time>.dmp for debugging,
//   3. runs the emergency callback (Palantir saves the composition for recovery),
// then exits. The work runs on a separate thread, so it also works after a stack overflow.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace palantir::sys {

struct CrashHandlerOptions {
  std::filesystem::path dumpDir;
  // Called once, best effort, from the crash thread while the crashed thread is stopped.
  std::function<void(const std::string& reason)> emergency;
  // Called last (e.g. to flush the log file).
  std::function<void()> flush;
  int keepDumps = 5;
};

void installCrashHandler(CrashHandlerOptions options);
// For testing the handler: "access", "abort", "throw", "stack".
[[noreturn]] void crashForTest(const std::string& kind);

}  // namespace palantir::sys
