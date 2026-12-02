// Log files. Everything Palantir (and the libraries it uses) prints to stdout and
// stderr still goes to the console, and is also copied, with a timestamp on each
// line, into  <config>/logs/palantir-YYYYMMDD-HHMMSS.log. The newest few logs are kept.
#pragma once

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

namespace palantir::sys {

class LogTee {
 public:
  LogTee() = default;
  ~LogTee() { stop(); }
  LogTee(const LogTee&) = delete;
  LogTee& operator=(const LogTee&) = delete;

  // Starts copying stdout/stderr into a new file in `dir`, keeping the newest `keep` logs.
  bool start(const std::filesystem::path& dir, int keep, std::string& error);
  // Restores stdout/stderr and closes the file (waits for everything written so far).
  void stop();
  bool running() const { return file_ != nullptr; }
  const std::filesystem::path& path() const { return path_; }
  // Best effort when the process is going down: flush the C streams and give the
  // copying threads a moment to write what is in the pipes.
  void flushForCrash();

 private:
  struct Stream {
    int target = -1;  // the original console / file descriptor
    int pipeRead = -1;
    std::thread reader;
    std::string partial;  // the line being printed, written once it is complete
  };
  void pump(Stream& s);
  void writeLine(const std::string& line);  // with a timestamp
  void flushPartial(Stream& s);

  Stream out_, err_;
  std::FILE* file_ = nullptr;
  std::filesystem::path path_;
  std::mutex fileMutex_;
};

// "palantir-20261202-143005.log" for the given time.
std::string logFileName(std::time_t t);
// Deletes the oldest palantir-*.log files in `dir` so at most `keep` remain.
void pruneLogs(const std::filesystem::path& dir, int keep);

}  // namespace palantir::sys
