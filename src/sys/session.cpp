#include "sys/session.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace palantir::sys {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::string stamp(std::time_t t) {
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
  return buf;
}

std::time_t writeTime(const fs::path& p) {
  std::error_code ec;
  const auto ft = fs::last_write_time(p, ec);
  if (ec) return 0;
  return std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(ft));
}

std::string u8(const fs::path& p) {
  const auto s = p.generic_u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

}  // namespace

int currentPid() {
#ifdef _WIN32
  return static_cast<int>(GetCurrentProcessId());
#else
  return static_cast<int>(getpid());
#endif
}

uint64_t currentProcessStartTime() {
#ifdef _WIN32
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  return (uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime;
#else
  return 0;
#endif
}

bool processAlive(int pid, uint64_t startTime) {
#ifdef _WIN32
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
  if (!h) return GetLastError() == ERROR_ACCESS_DENIED;  // exists but not ours to open: assume alive
  DWORD code = 0;
  bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
  if (alive && startTime != 0) {  // the id may have been reused by another process
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(h, &created, &exited, &kernel, &user))
      alive = ((uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime) == startTime;
  }
  CloseHandle(h);
  return alive;
#else
  (void)startTime;
  return kill(pid, 0) == 0;
#endif
}

bool Session::begin(const fs::path& configDir, std::string& error) {
  dir_ = configDir;
  std::error_code ec;
  fs::create_directories(dir_ / "sessions", ec);
  fs::create_directories(dir_ / "recovery", ec);
  if (ec) { error = "cannot create " + (dir_ / "recovery").string() + ": " + ec.message(); return false; }
  sessionFile_ = dir_ / "sessions" / (std::to_string(currentPid()) + ".json");
  write();
  return true;
}

void Session::write() {
  if (sessionFile_.empty()) return;
  const json j = {{"pid", currentPid()}, {"start", currentProcessStartTime()}, {"file", u8(openFile_)}, {"began", std::time(nullptr)}};
  std::ofstream(sessionFile_) << j.dump();
}

void Session::setOpenFile(const fs::path& file) {
  if (file == openFile_) return;
  openFile_ = file;
  write();
}

fs::path Session::autosavePath() const { return dir_ / "recovery" / ("autosave-" + std::to_string(currentPid()) + ".palantir"); }

fs::path Session::crashSavePath() const {
  return dir_ / "recovery" / ("crash-" + std::to_string(currentPid()) + "-" + stamp(std::time(nullptr)) + ".palantir");
}

void Session::end() {
  if (sessionFile_.empty()) return;
  std::error_code ec;
  fs::remove(autosavePath(), ec);
  fs::remove(sessionFile_, ec);
  sessionFile_.clear();
}

std::optional<Recovery> findRecovery(const fs::path& configDir, const AliveFn& alive) {
  std::optional<Recovery> best;
  fs::file_time_type bestTime{};
  std::error_code ec;
  for (auto& e : fs::directory_iterator(configDir / "sessions", ec)) {
    if (e.path().extension() != ".json") continue;
    json j;
    try {
      std::ifstream f(e.path());
      j = json::parse(f);
    } catch (...) {
      continue;
    }
    const int pid = j.value("pid", 0);
    if (pid == currentPid() || alive(pid, j.value("start", uint64_t{0}))) continue;
    Recovery r;
    fs::file_time_type newest{};
    r.session = e.path();
    const std::string original = j.value("file", "");
    r.original = fs::path(reinterpret_cast<const char8_t*>(original.c_str()));
    const std::string ps = std::to_string(pid);
    for (auto& f : fs::directory_iterator(configDir / "recovery", ec)) {
      const std::string n = f.path().filename().string();
      const bool crash = n.rfind("crash-" + ps + "-", 0) == 0, autosave = n == "autosave-" + ps + ".palantir";
      if (!crash && !autosave) continue;
      const auto t = fs::last_write_time(f.path(), ec);
      if (r.file.empty() || t >= newest) { r.file = f.path(); newest = t; r.crashSave = crash; }
    }
    r.savedAt = writeTime(r.file);
    if (r.file.empty()) {  // nothing to offer
      std::error_code rm;
      fs::remove(r.session, rm);
      continue;
    }
    if (!best) {
      best = r;
      bestTime = newest;
    } else if (newest > bestTime) {
      r.olderSessions = std::move(best->olderSessions);
      r.olderSessions.push_back(best->session);
      best = r;
      bestTime = newest;
    } else {
      best->olderSessions.push_back(r.session);
    }
  }
  return best;
}

void finishRecovery(const Recovery& r, int keepCrashSaves) {
  std::error_code ec;
  const fs::path dir = r.session.parent_path().parent_path() / "recovery";
  for (const fs::path& s : r.olderSessions) {  // an older state is no use once this one is settled
    fs::remove(dir / ("autosave-" + s.stem().string() + ".palantir"), ec);
    fs::remove(s, ec);
  }
  fs::remove(dir / ("autosave-" + r.session.stem().string() + ".palantir"), ec);
  fs::remove(r.session, ec);
  std::vector<fs::path> crashes;
  for (auto& f : fs::directory_iterator(dir, ec))
    if (f.path().filename().string().rfind("crash-", 0) == 0) crashes.push_back(f.path());
  std::sort(crashes.begin(), crashes.end(), [](const fs::path& a, const fs::path& b) {
    std::error_code e1, e2;
    return fs::last_write_time(a, e1) > fs::last_write_time(b, e2);
  });
  for (size_t i = static_cast<size_t>(std::max(keepCrashSaves, 0)); i < crashes.size(); ++i) fs::remove(crashes[i], ec);
}

}  // namespace palantir::sys
