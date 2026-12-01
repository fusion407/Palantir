// Audio capture from the default input device (miniaudio). The device
// callback only writes into a ring buffer; the render thread reads the most
// recent samples for analysis.
#pragma once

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

  // Opens the system default capture device (mono, 48 kHz). Returns false with `error` on failure.
  bool start(std::string& error);
  void stop();
  bool running() const;
  const std::string& deviceName() const;
  float sampleRate() const;

  // Copies the most recent `count` samples (oldest first) into `out`.
  void latest(size_t count, std::vector<float>& out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::audio
