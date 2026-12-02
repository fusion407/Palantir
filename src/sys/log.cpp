#include "sys/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#define PL_PIPE(fds) _pipe(fds, 1 << 16, _O_BINARY)
#define PL_DUP _dup
#define PL_DUP2 _dup2
#define PL_READ _read
#define PL_WRITE _write
#define PL_CLOSE _close
#else
#include <unistd.h>
#define PL_PIPE(fds) pipe(fds)
#define PL_DUP dup
#define PL_DUP2 dup2
#define PL_READ read
#define PL_WRITE write
#define PL_CLOSE close
#endif

namespace palantir::sys {

namespace fs = std::filesystem;

std::string logFileName(std::time_t t) {
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[64];
  std::strftime(buf, sizeof buf, "palantir-%Y%m%d-%H%M%S.log", &tm);
  return buf;
}

void pruneLogs(const fs::path& dir, int keep) {
  std::vector<fs::path> logs;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(dir, ec)) {
    const std::string n = e.path().filename().string();
    if (n.rfind("palantir-", 0) == 0 && e.path().extension() == ".log") logs.push_back(e.path());
  }
  if (static_cast<int>(logs.size()) <= keep) return;
  std::sort(logs.begin(), logs.end());  // names sort by time
  for (size_t i = 0; i + static_cast<size_t>(std::max(keep, 0)) < logs.size(); ++i) fs::remove(logs[i], ec);
}

bool LogTee::start(const fs::path& dir, int keep, std::string& error) {
  if (running()) return true;
  std::error_code ec;
  fs::create_directories(dir, ec);
  pruneLogs(dir, std::max(keep - 1, 0));  // room for the new one
  path_ = dir / logFileName(std::time(nullptr));
#ifdef _WIN32
  file_ = _wfsopen(path_.c_str(), L"wb", _SH_DENYWR);  // others may read it while we run
#else
  file_ = std::fopen(path_.c_str(), "wb");
#endif
  if (!file_) { error = "cannot create " + path_.string(); return false; }
  std::fflush(stdout);
  std::fflush(stderr);
  // Unbuffered C streams: a line reaches the log as soon as it is printed, crash or not.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::setvbuf(stderr, nullptr, _IONBF, 0);
  for (auto [s, fd] : {std::pair{&out_, 1}, std::pair{&err_, 2}}) {
    int fds[2];
    if (PL_PIPE(fds) != 0) { error = "cannot create a pipe"; stop(); return false; }
    s->target = PL_DUP(fd);
    PL_DUP2(fds[1], fd);
    PL_CLOSE(fds[1]);  // fd now holds the write end
    s->pipeRead = fds[0];
    s->reader = std::thread([this, s] { pump(*s); });
  }
  std::printf("[log] %s\n", path_.string().c_str());
  return true;
}

void LogTee::writeLine(const std::string& line) {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  const int ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char stamp[32];
  std::snprintf(stamp, sizeof stamp, "%02d:%02d:%02d.%03d ", tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
  std::lock_guard<std::mutex> lock(fileMutex_);
  if (!file_) return;
  std::fwrite(stamp, 1, std::strlen(stamp), file_);
  std::fwrite(line.data(), 1, line.size(), file_);
  std::fflush(file_);
}

void LogTee::flushPartial(Stream& s) {
  if (s.partial.empty()) return;
  writeLine(s.partial + "\n");
  s.partial.clear();
}

void LogTee::pump(Stream& s) {
  char buf[4096];
  for (;;) {
    const int n = PL_READ(s.pipeRead, buf, sizeof buf);
    if (n <= 0) break;
    PL_WRITE(s.target, buf, static_cast<unsigned>(n));
    // Whole lines only, so lines from stdout and stderr never mix in the file.
    s.partial.append(buf, static_cast<size_t>(n));
    size_t from = 0;
    for (size_t nl; (nl = s.partial.find('\n', from)) != std::string::npos; from = nl + 1) writeLine(s.partial.substr(from, nl + 1 - from));
    s.partial.erase(0, from);
  }
  flushPartial(s);
}

void LogTee::flushForCrash() {
  if (!running()) return;
  std::fflush(stdout);
  std::fflush(stderr);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  // Lines still being printed (no newline yet): written as they are (racy, but the process is ending).
  flushPartial(out_);
  flushPartial(err_);
}

void LogTee::stop() {
  std::fflush(stdout);
  std::fflush(stderr);
  for (auto [s, fd] : {std::pair{&out_, 1}, std::pair{&err_, 2}}) {
    if (s->target < 0) continue;
    PL_DUP2(s->target, fd);  // closes the pipe's write end: the reader sees end of file
    if (s->reader.joinable()) s->reader.join();
    PL_CLOSE(s->pipeRead);
    PL_CLOSE(s->target);
    s->target = s->pipeRead = -1;
  }
  std::lock_guard<std::mutex> lock(fileMutex_);
  if (file_) std::fclose(file_);
  file_ = nullptr;
}

}  // namespace palantir::sys
