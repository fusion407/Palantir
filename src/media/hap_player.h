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

  // Render thread: ask for a frame. Non-blocking.
  void request(size_t frame);
  // Render thread: if a newer decoded frame is ready, swaps it into `dxt` and returns true.
  bool takeReady(std::vector<uint8_t>& dxt, size_t& frame);

  // Threads in the shared decode pool (for diagnostics).
  static size_t poolThreads();

  struct State;  // shared with the decode pool

 private:
  std::shared_ptr<State> state_;
};

}  // namespace palantir::media
