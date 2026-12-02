// Sound out (miniaudio playback, 48 kHz stereo): plays the sound tracks of the movie clips
// that are on the output. Each frame the render thread says which tracks play, where their
// playheads are, how fast and how loud (setVoices); the device callback mixes them, follows
// small timing differences smoothly and jumps on big ones (a loop, a cue, a retrigger).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "media/video_file.h"

namespace palantir::audio {

struct Voice {
  uint64_t key = 0;  // one play-through of a clip; a new key starts the sound again
  std::shared_ptr<const media::PcmTrack> pcm;
  double position = 0;  // seconds into the track, now
  double speed = 1;     // playback rate (also changes the pitch); <= 0 is silent
  float gain = 1;       // 0..1
};

class AudioOutput {
 public:
  AudioOutput();
  ~AudioOutput();
  AudioOutput(const AudioOutput&) = delete;
  AudioOutput& operator=(const AudioOutput&) = delete;

  // Names of the playback devices (index order is what start() takes).
  static std::vector<std::string> devices();
  // Opens a playback device; -1 = the system default (which follows Windows' default).
  bool start(std::string& error, int device = -1);
  void stop();
  bool running() const;
  const std::string& deviceName() const;
  void setMasterGain(float g);

  // Render thread, once a frame: the voices that should sound now. Missing ones fade out.
  void setVoices(const std::vector<Voice>& voices);
  // Peak level of the mix since the last call (0..1+), for a meter and tests.
  float takePeak();

  // Mixes `frames` stereo frames into `out` (interleaved); what the device callback runs.
  // Public so tests can drive the mixer without a sound card.
  void mix(float* out, uint32_t frames);
  static constexpr int kRate = 48000;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::audio
