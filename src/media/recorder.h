// Records the output to a Hap (DXT1) QuickTime movie. The render thread
// hands over raw RGBA frames; a pool of worker threads DXT-compresses and
// snappy-encodes them; a writer keeps frames in order. If the encoders fall
// behind, frames are dropped (and counted) instead of stalling the show.
// Recorded files play back in Palantir (drag them onto the grid).
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "media/mov.h"

namespace palantir::media {

class Recorder {
 public:
  ~Recorder();
  // `startTime`: the recording's time zero (engine seconds); by default, the first frame's time.
  bool start(const std::filesystem::path& path, int width, int height, int fps, std::string& error, double startTime = -1);
  // Finishes the file: waits for queued frames to be encoded. Returns false if writing failed.
  bool stop();
  bool recording() const { return running_; }

  // True when the caller should capture a frame for engine time `now`.
  bool wantsFrame(double now) const { return running_ && now >= nextFrameTime_; }
  // Takes ownership of one bottom-up RGBA frame (GL readback order). Frames sit on a
  // fixed time grid: a skipped or dropped slot repeats the previous frame, so the
  // video always lasts exactly as long as the recording and audio stays in sync.
  void push(std::vector<uint8_t>&& rgba, double now);
  // Sound: call once right after start() (before any audio), then pushAudio() with the
  // samples captured since the recording started, in order (mono or interleaved, -1..1).
  void enableAudio(int sampleRate, int channels);
  void pushAudio(const float* samples, size_t count);
  bool hasAudio() const { return audioChannels_ > 0; }
  double audioSeconds() const;

  int width() const { return w_; }
  int height() const { return h_; }
  uint64_t framesWritten() const { return written_; }
  uint64_t framesDropped() const { return dropped_; }
  double seconds() const { return fps_ ? static_cast<double>(written_) / fps_ : 0; }
  const std::filesystem::path& path() const { return path_; }

  // Encodes one bottom-up RGBA frame to a Hap1 sample (exposed for tests).
  static std::vector<uint8_t> encodeHap1(const uint8_t* rgba, int w, int h);

 private:
  void worker();

  std::filesystem::path path_;
  MovWriter mov_;
  int w_ = 0, h_ = 0, fps_ = 30;
  std::atomic<bool> running_{false};
  double startTime_ = -1, nextFrameTime_ = 0;
  uint64_t nextIndex_ = 0, nextToWrite_ = 0;
  std::atomic<uint64_t> written_{0}, dropped_{0};

  std::mutex m_;
  std::condition_variable cv_;
  bool quit_ = false;
  std::deque<std::pair<uint64_t, std::vector<uint8_t>>> queue_;     // raw frames
  std::map<uint64_t, std::vector<uint8_t>> done_;                   // encoded, waiting for order
  std::vector<std::thread> workers_;
  size_t inFlight_ = 0;
  int audioRate_ = 0, audioChannels_ = 0;
  void writeReady();  // writes contiguous frames (caller holds m_)
};

}  // namespace palantir::media
