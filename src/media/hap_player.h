// Hap movie playback. Frames are read and decompressed (snappy -> DXT/BC
// blocks) by a shared decode pool, so the render thread only uploads
// compressed textures. One pool serves every movie clip, sized to the CPU,
// instead of one thread per clip.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "media/mov.h"

namespace palantir::media {

enum class HapKind { DXT1, DXT5, YCoCgDXT5, YCoCgAlpha, BC7 };

struct HapInfo {
  std::string codec;
  HapKind kind = HapKind::DXT1;
  int width = 0, height = 0;
  double fps = 30;
  size_t frames = 0;
  unsigned glFormat = 0;       // GL compressed internal format of the colour texture
  size_t bytesPerFrame = 0;    // colour texture bytes
  unsigned alphaGlFormat = 0;  // Hap Q Alpha: second (RGTC1) texture, else 0
  size_t alphaBytes = 0;       // stored right after the colour bytes in a decoded frame
};

// Opens the file just to read metadata; used for the browser and thumbnails.
bool probeHap(const std::filesystem::path& path, HapInfo& info, std::string& error);

class HapPlayer {
 public:
  HapPlayer();
  ~HapPlayer();
  bool open(const std::filesystem::path& path, std::string& error);
  const HapInfo& info() const;

  // Render thread: ask for a frame. Non-blocking. With readAhead, the next frames in
  // the direction of play are decoded too (playback); without, only this one (thumbnails).
  void request(size_t frame, bool readAhead = true);
  // Frees decoded frames (a clip that is no longer drawn), except a primed frame.
  void trim();
  // Preloads `frames` (an idle clip's start frame, then cue frames; up to 5) and keeps
  // them cached, so the clip shows them at once when fired or jumped to a cue.
  // Call while the clip is not playing; cheap when already done.
  void prime(const std::vector<size_t>& frames);
  // Render thread: if a newer decoded frame is ready, swaps it into `dxt` and returns true.
  bool takeReady(std::vector<uint8_t>& dxt, size_t& frame);

  // Threads in the shared decode pool (for diagnostics).
  static size_t poolThreads();
  // Frames decoded since the last call, with the average time per frame spent
  // reading the file and decompressing (snappy). Resets the counters.
  struct DecodeStats { uint64_t frames = 0; double readMs = 0, decodeMs = 0; };
  static DecodeStats takeDecodeStats();

  struct State;  // shared with the decode pool

 private:
  std::shared_ptr<State> state_;
};

}  // namespace palantir::media
