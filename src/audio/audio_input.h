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

  // Names of the inputs (index order is what start() takes): the capture devices
  // (microphones, line in), then each playback device as "<name> - what's playing":
  // a loopback of everything Windows plays through it (WASAPI), e.g. music from another app.
  static std::vector<std::string> devices();
  static constexpr const char* kLoopbackSuffix = " - what's playing";
  // Opens a capture device (all its channels, 48 kHz); -1 = the system default. Returns false with `error` on failure.
  bool start(std::string& error, int device = -1);
  void stop();
  bool running() const;
  const std::string& deviceName() const;
  float sampleRate() const;
  int channels() const;  // channels the open device delivers (0 when closed)
  // Which channel readNew() streams: -1 = all channels mixed, else 0-based. Analysis always uses the mix.
  void setStreamChannel(int channel);

  // Copies the most recent `count` samples of the mix (oldest first) into `out`.
  void latest(size_t count, std::vector<float>& out) const;
  // Appends every sample of the stream channel received since the previous call (gap-free, for decoders).
  void readNew(std::vector<float>& out);
  // Another gap-free reader with its own position (e.g. the recorder), on the channel mix.
  // Start with cursor = totalSamples(). If the reader fell further behind than the ring
  // holds, the lost samples come back as silence, so time stays continuous.
  void readMixSince(uint64_t& cursor, std::vector<float>& out) const;
  uint64_t totalSamples() const;

  // Stereo: channels 1 and 2 of the device (a mono device gives the same signal on both).
  // Interleaved L,R frames. Same cursor rules as readMixSince (cursor counts frames).
  void readStereoSince(uint64_t& cursor, std::vector<float>& out) const;
  // The most recent `frames` stereo frames, interleaved, oldest first.
  void latestStereo(size_t frames, std::vector<float>& out) const;
  // 2 when the device has at least two channels, 1 for a mono device, 0 when closed.
  int stereoChannels() const { return channels() >= 2 ? 2 : channels() > 0 ? 1 : 0; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  uint64_t readTotal_ = 0;
};

}  // namespace palantir::audio
