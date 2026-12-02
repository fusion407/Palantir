// M24: log files, crash-recovery sessions. (The crash handler itself is checked by
// running palantir with --crash-test, since it ends the process.)
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "sys/log.h"
#include "sys/session.h"
#include "test.h"

using namespace palantir;
namespace fs = std::filesystem;

namespace {
fs::path freshDir(const char* name) {
  const fs::path d = fs::temp_directory_path() / name;
  std::error_code ec;
  fs::remove_all(d, ec);
  fs::create_directories(d);
  return d;
}
void touch(const fs::path& p, const std::string& text = "x") { std::ofstream(p) << text; }
std::string slurp(const fs::path& p) {
  std::ifstream f(p);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}
}  // namespace

TEST(log_file_names_and_pruning) {
  std::tm tm{};
  tm.tm_year = 126; tm.tm_mon = 11; tm.tm_mday = 2; tm.tm_hour = 14; tm.tm_min = 30; tm.tm_sec = 5; tm.tm_isdst = -1;
  CHECK(sys::logFileName(std::mktime(&tm)) == "palantir-20261202-143005.log");
  const fs::path d = freshDir("palantir_test_logs");
  for (int i = 1; i <= 5; ++i) touch(d / ("palantir-2026120" + std::to_string(i) + "-000000.log"));
  touch(d / "other.txt");
  sys::pruneLogs(d, 3);
  CHECK(!fs::exists(d / "palantir-20261201-000000.log") && !fs::exists(d / "palantir-20261202-000000.log"));
  CHECK(fs::exists(d / "palantir-20261205-000000.log") && fs::exists(d / "other.txt"));
  fs::remove_all(d);
}

TEST(log_tee_copies_stdout_and_stderr_with_timestamps) {
  const fs::path d = freshDir("palantir_test_logtee");
  fs::path file;
  {
    sys::LogTee tee;
    std::string err;
    CHECK(tee.start(d, 10, err));
    file = tee.path();
    std::printf("hello from stdout\n");
    std::fprintf(stderr, "hello from stderr\n");
    std::printf("partial ");
    std::printf("line\n");
    tee.stop();
  }
  const std::string log = slurp(file);
  if (log.find("hello from stderr") == std::string::npos || log.find("hello from stdout") == std::string::npos)
    std::printf("  log was: [%s]\n", log.c_str());
  CHECK(log.find("hello from stdout") != std::string::npos && log.find("hello from stderr") != std::string::npos);
  CHECK(log.find("partial line") != std::string::npos);  // one timestamp for a line printed in pieces
  // Every line starts with HH:MM:SS.mmm
  bool stamped = true;
  std::istringstream lines(log);
  for (std::string l; std::getline(lines, l);) stamped &= l.size() > 13 && l[2] == ':' && l[5] == ':' && l[8] == '.' && l[12] == ' ';
  CHECK(stamped);
  std::printf("  (stdout restored)\n");
  fs::remove_all(d);
}

TEST(process_alive_checks) {
  CHECK(sys::processAlive(sys::currentPid(), sys::currentProcessStartTime()));
  CHECK(sys::processAlive(sys::currentPid(), 0));
  CHECK(!sys::processAlive(sys::currentPid(), sys::currentProcessStartTime() + 1));  // a reused id
  CHECK(!sys::processAlive(0x7FFFFFF0, 0));
}

TEST(recovery_offers_the_newest_save_of_a_dead_session) {
  const fs::path cfg = freshDir("palantir_test_recovery");
  sys::Session me;
  std::string err;
  CHECK(me.begin(cfg, err));
  me.setOpenFile("C:/shows/live.palantir");
  touch(me.autosavePath());
  CHECK(!sys::findRecovery(cfg).has_value());  // our own session is never offered
  // A dead session (pid 4242) with an autosave and, later, a crash save.
  touch(cfg / "sessions" / "4242.json", R"({"pid":4242,"start":1,"file":"D:/show.palantir"})");
  touch(cfg / "recovery" / "autosave-4242.palantir");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  touch(cfg / "recovery" / "crash-4242-20261202-120000.palantir");
  // A dead session with nothing saved, and a live one.
  touch(cfg / "sessions" / "5555.json", R"({"pid":5555,"start":1,"file":""})");
  touch(cfg / "sessions" / "6666.json", R"({"pid":6666,"start":1,"file":""})");
  touch(cfg / "recovery" / "autosave-6666.palantir");
  const sys::AliveFn alive = [](int pid, uint64_t) { return pid == 6666; };
  auto r = sys::findRecovery(cfg, alive);
  CHECK(r.has_value());
  CHECK(r->file.filename() == "crash-4242-20261202-120000.palantir" && r->crashSave && r->original == fs::path("D:/show.palantir"));
  CHECK(!fs::exists(cfg / "sessions" / "5555.json"));  // nothing to offer: cleaned up
  CHECK(fs::exists(cfg / "sessions" / "6666.json"));   // alive: untouched
  // Older crash saves beyond the newest N are removed; the offered session is closed.
  touch(cfg / "recovery" / "crash-1-20261201-000000.palantir");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  touch(cfg / "recovery" / "crash-4242-20261202-120000.palantir");  // newest again
  sys::finishRecovery(*r, 1);
  CHECK(!fs::exists(cfg / "sessions" / "4242.json") && !fs::exists(cfg / "recovery" / "autosave-4242.palantir"));
  CHECK(fs::exists(cfg / "recovery" / "crash-4242-20261202-120000.palantir") && !fs::exists(cfg / "recovery" / "crash-1-20261201-000000.palantir"));
  CHECK(!sys::findRecovery(cfg, alive).has_value());
  // Only an autosave: offered as such.
  touch(cfg / "sessions" / "7777.json", R"({"pid":7777,"start":1})");
  touch(cfg / "recovery" / "autosave-7777.palantir");
  r = sys::findRecovery(cfg, alive);
  CHECK(r && !r->crashSave && r->original.empty() && r->olderSessions.empty());
  // Several ended sessions: the newest is offered and settling it closes the others too.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  touch(cfg / "sessions" / "8888.json", R"({"pid":8888,"start":1})");
  touch(cfg / "recovery" / "autosave-8888.palantir");
  r = sys::findRecovery(cfg, alive);
  CHECK(r && r->file.filename() == "autosave-8888.palantir" && r->olderSessions.size() == 1);
  sys::finishRecovery(*r);
  CHECK(!fs::exists(cfg / "sessions" / "7777.json") && !fs::exists(cfg / "recovery" / "autosave-7777.palantir"));
  CHECK(!sys::findRecovery(cfg, alive).has_value());
  // A clean exit leaves nothing behind.
  me.end();
  CHECK(!fs::exists(me.autosavePath()) && !fs::exists(cfg / "sessions" / (std::to_string(sys::currentPid()) + ".json")));
  fs::remove_all(cfg);
}
