// Crash recovery. While Palantir runs it keeps a session file
//   <config>/sessions/<pid>.json   (process id, start time, the open composition)
// and autosaves the composition, when it has changed, to
//   <config>/recovery/autosave-<pid>.palantir
// A crash also writes recovery/crash-<pid>-<time>.palantir. A clean exit removes the
// session file and the autosave. At the next start, a session file whose process is
// gone means that session ended unexpectedly: its newest recovery file is offered.
#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace palantir::sys {

struct Recovery {
  std::filesystem::path session;  // the stale session file
  std::filesystem::path file;     // the newest composition saved for it (may be empty)
  std::filesystem::path original; // the composition that session had open, if any
  std::time_t savedAt = 0;        // when `file` was written
  bool crashSave = false;         // written by the crash handler (else the last autosave)
  std::vector<std::filesystem::path> olderSessions;  // other ended sessions: closed along with this one
};

// Is process `pid`, started at `startTime` (platform ticks, 0 = unknown), still running?
using AliveFn = std::function<bool(int pid, uint64_t startTime)>;
bool processAlive(int pid, uint64_t startTime);
int currentPid();
uint64_t currentProcessStartTime();

class Session {
 public:
  // Writes the session file. Returns false (and an error) if the folders can't be written.
  bool begin(const std::filesystem::path& configDir, std::string& error);
  void setOpenFile(const std::filesystem::path& file);  // rewrites the session file when it changes
  // Clean exit: removes the session file and the autosave.
  void end();
  std::filesystem::path autosavePath() const;
  std::filesystem::path crashSavePath() const;  // a new name each call
  bool active() const { return !sessionFile_.empty(); }

 private:
  void write();
  std::filesystem::path dir_, sessionFile_, openFile_;
};

// The newest save of the sessions that ended unexpectedly (the others are listed in olderSessions).
// Sessions with no recovery file are cleaned up (nothing to offer).
std::optional<Recovery> findRecovery(const std::filesystem::path& configDir, const AliveFn& alive = processAlive);
// The user opened or declined it: remove its session file and autosave. Crash saves are
// kept (the newest `keepCrashSaves` of them).
void finishRecovery(const Recovery& r, int keepCrashSaves = 5);

}  // namespace palantir::sys
