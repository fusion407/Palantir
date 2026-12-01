// Audio capture from the default input device (miniaudio). The device
// callback only writes into a ring buffer; the render thread reads the most
// recent samples for analysis.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace palantir::audio {

class AudioInput {
 public:
  AudioInput();
  ~AudioInput();
  AudioInput(const AudioInput&) = delete;
  AudioInput& operator=(const AudioInput&) = delete;

  // Names of the capture devices (index order is what start() takes).
  static std::vector<std::string> devices();
  // Opens a capture device (mono, 48 kHz); -1 = the system default. Returns false with `error` on failure.
  bool start(std::string& error, int device = -1);
  void stop();
  bool running() const;
  const std::string& deviceName() const;
  float sampleRate() const;

  // Copies the most recent `count` samples (oldest first) into `out`.
  void latest(size_t count, std::vector<float>& out) const;
  // Appends every sample received since the previous call (a gap-free stream for decoders).
  void readNew(std::vector<float>& out);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  uint64_t readTotal_ = 0;
};

}  // namespace palantir::audio
