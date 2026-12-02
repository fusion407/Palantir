#include "sys/crash.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace palantir::sys {

namespace fs = std::filesystem;

namespace {

CrashHandlerOptions g_opt;
std::atomic<bool> g_crashing{false};
char g_reason[512] = "";  // set before raising kCrashCode for non-SEH failures

#ifdef _WIN32
constexpr DWORD kCrashCode = 0xE0504C31;  // raised by the C++ / CRT hooks below ("PL1")

std::string stamp() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_s(&tm, &t);
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
  return buf;
}

// An uncaught MSVC C++ exception (code 0xE06D7363) reaches the filter before std::terminate.
// Its record holds the thrown object and its type list; if one of the types is std::exception,
// read what(). (x64 layout from the compiler's ehdata.h; offsets are relative to the image base.)
constexpr DWORD kCppException = 0xE06D7363;
struct EhThrowInfo { DWORD attributes; int unwind, forwardCompat, catchableTypes; };
struct EhCatchableType { DWORD properties; int type; int mdisp, pdisp, vdisp; int size, copy; };
struct EhTypeDescriptor { const void* vtable; void* spare; char name[1]; };

const char* cppExceptionWhat(const EXCEPTION_RECORD& r) {
  if (r.ExceptionCode != kCppException || r.NumberParameters < 4) return nullptr;
  __try {
    const auto* object = reinterpret_cast<const char*>(r.ExceptionInformation[1]);
    const auto* info = reinterpret_cast<const EhThrowInfo*>(r.ExceptionInformation[2]);
    const auto base = static_cast<uintptr_t>(r.ExceptionInformation[3]);
    if (!object || !info) return nullptr;
    const int* types = reinterpret_cast<const int*>(base + static_cast<uintptr_t>(info->catchableTypes));
    for (int i = 0; i < types[0]; ++i) {
      const auto* ct = reinterpret_cast<const EhCatchableType*>(base + static_cast<uintptr_t>(types[1 + i]));
      const auto* td = reinterpret_cast<const EhTypeDescriptor*>(base + static_cast<uintptr_t>(ct->type));
      if (std::strcmp(td->name, ".?AVexception@std@@") == 0)
        return reinterpret_cast<const std::exception*>(object + ct->mdisp)->what();
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  return nullptr;
}

std::string describe(const EXCEPTION_POINTERS* ep) {
  if (!ep || !ep->ExceptionRecord) return "unknown failure";
  const EXCEPTION_RECORD& r = *ep->ExceptionRecord;
  char buf[256];
  switch (r.ExceptionCode) {
    case kCrashCode: return g_reason;
    case kCppException: {
      const char* what = cppExceptionWhat(r);
      return what ? std::string("uncaught exception: ") + what : "uncaught C++ exception (not a std::exception)";
    }
    case EXCEPTION_ACCESS_VIOLATION:
      std::snprintf(buf, sizeof buf, "access violation %s address %p at %p",
                    r.NumberParameters >= 2 && r.ExceptionInformation[0] == 1 ? "writing" : r.NumberParameters >= 2 && r.ExceptionInformation[0] == 8 ? "executing" : "reading",
                    r.NumberParameters >= 2 ? reinterpret_cast<void*>(r.ExceptionInformation[1]) : nullptr, r.ExceptionAddress);
      return buf;
    case EXCEPTION_STACK_OVERFLOW: std::snprintf(buf, sizeof buf, "stack overflow at %p", r.ExceptionAddress); return buf;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: std::snprintf(buf, sizeof buf, "integer divide by zero at %p", r.ExceptionAddress); return buf;
    case EXCEPTION_ILLEGAL_INSTRUCTION: std::snprintf(buf, sizeof buf, "illegal instruction at %p", r.ExceptionAddress); return buf;
    default: std::snprintf(buf, sizeof buf, "exception 0x%08lX at %p", static_cast<unsigned long>(r.ExceptionCode), r.ExceptionAddress); return buf;
  }
}

void pruneDumps() {
  std::vector<fs::path> dumps;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(g_opt.dumpDir, ec))
    if (e.path().extension() == ".dmp") dumps.push_back(e.path());
  std::sort(dumps.begin(), dumps.end());  // names sort by time
  const size_t keep = static_cast<size_t>(std::max(g_opt.keepDumps, 1));
  for (size_t i = 0; i + keep < dumps.size(); ++i) fs::remove(dumps[i], ec);
}

struct CrashJob {
  EXCEPTION_POINTERS* ep;
  DWORD threadId;
};

DWORD WINAPI crashThread(LPVOID param) {
  const CrashJob& job = *static_cast<CrashJob*>(param);
  const std::string reason = describe(job.ep);
  std::fprintf(stderr, "[crash] Palantir crashed: %s\n", reason.c_str());
  // Minidump: the crashed thread's stack plus every thread's, enough to see where it happened.
  std::error_code ec;
  fs::create_directories(g_opt.dumpDir, ec);
  const fs::path dump = g_opt.dumpDir / ("palantir-" + stamp() + ".dmp");
  HANDLE f = CreateFileW(dump.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION mei{job.threadId, job.ep, FALSE};
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
    const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, type, job.ep ? &mei : nullptr, nullptr, nullptr);
    CloseHandle(f);
    if (ok) std::fprintf(stderr, "[crash] crash dump: %s\n", dump.string().c_str());
    else fs::remove(dump, ec);
    pruneDumps();
  }
  if (g_opt.emergency) {
    try {
      g_opt.emergency(reason);
    } catch (...) {
      std::fprintf(stderr, "[crash] emergency save failed\n");
    }
  }
  if (g_opt.flush) g_opt.flush();
  return 0;
}

[[noreturn]] void handle(EXCEPTION_POINTERS* ep) {
  if (g_crashing.exchange(true)) {  // a second failure while handling the first
    Sleep(30000);                   // let the first finish; it terminates the process
    TerminateProcess(GetCurrentProcess(), 3);
  }
  CrashJob job{ep, GetCurrentThreadId()};
  // Own thread with its own stack: this works after a stack overflow too.
  if (HANDLE t = CreateThread(nullptr, 1u << 20, crashThread, &job, 0, nullptr)) {
    WaitForSingleObject(t, 30000);
    CloseHandle(t);
  }
  TerminateProcess(GetCurrentProcess(), 3);
  for (;;) {}
}

LONG WINAPI unhandledFilter(EXCEPTION_POINTERS* ep) { handle(ep); }

// Non-SEH failures become an SEH exception, so they go through the same filter with a
// proper context for the dump.
[[noreturn]] void raiseCrash(const char* reason) {
  std::snprintf(g_reason, sizeof g_reason, "%s", reason);
  RaiseException(kCrashCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
  std::_Exit(3);
}

void onTerminate() {
  std::string reason = "std::terminate (an uncaught exception or a failed noexcept)";
  if (std::exception_ptr e = std::current_exception()) {
    try {
      std::rethrow_exception(e);
    } catch (const std::exception& x) {
      reason = std::string("uncaught exception: ") + x.what();
    } catch (...) {
      reason = "uncaught exception of an unknown type";
    }
  }
  raiseCrash(reason.c_str());
}

void onAbort(int) { raiseCrash("abort() was called"); }
void onPureCall() { raiseCrash("pure virtual function call"); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
  raiseCrash("invalid argument passed to a C runtime function");
}

#pragma warning(push)
#pragma warning(disable : 4717)  // recursive on all paths: that is the point
int recurse(int n) {
  volatile char pad[4096];
  pad[0] = static_cast<char>(n);
  return recurse(n + 1) + pad[0];
}
#pragma warning(pop)
#endif

}  // namespace

void installCrashHandler(CrashHandlerOptions options) {
  g_opt = std::move(options);
#ifdef _WIN32
  SetUnhandledExceptionFilter(unhandledFilter);
  std::set_terminate(onTerminate);
  std::signal(SIGABRT, onAbort);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);  // no dialog, no fast-fail past our handler
  _set_purecall_handler(onPureCall);
  _set_invalid_parameter_handler(onInvalidParameter);
  ULONG stack = 64 * 1024;  // room for the filter to run on the main thread after a stack overflow
  SetThreadStackGuarantee(&stack);
#endif
}

void crashForTest(const std::string& kind) {
  std::fprintf(stderr, "[crash-test] %s\n", kind.c_str());
  if (kind == "abort") std::abort();
  if (kind == "throw") throw std::runtime_error("test exception from --crash-test");
#ifdef _WIN32
  if (kind == "stack") std::printf("%d\n", recurse(0));
#endif
  *static_cast<volatile int*>(nullptr) = 1;  // "access"
  std::abort();
}

}  // namespace palantir::sys
