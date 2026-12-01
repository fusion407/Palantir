// Hap movie playback: a worker thread reads + decompresses frames (snappy →
// DXT/BC blocks) so the render thread only does a compressed texture upload.
#pragma once

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "media/mov.h"

namespace palantir::media {

enum class HapKind { DXT1, DXT5, YCoCgDXT5, BC7 };

struct HapInfo {
  std::string codec;
  HapKind kind = HapKind::DXT1;
  int width = 0, height = 0;
  double fps = 30;
  size_t frames = 0;
  unsigned glFormat = 0;  // GL compressed internal format to upload with
  size_t bytesPerFrame = 0;
};

// Opens the file just to read metadata; used for the browser and thumbnails.
bool probeHap(const std::filesystem::path& path, HapInfo& info, std::string& error);

class HapPlayer {
 public:
  ~HapPlayer();
  bool open(const std::filesystem::path& path, std::string& error);
  const HapInfo& info() const { return info_; }

  // Render thread: ask for a frame. Non-blocking.
  void request(size_t frame);
  // Render thread: if a newer decoded frame is ready, copies it out and returns true.
  bool takeReady(std::vector<uint8_t>& dxt, size_t& frame);

 private:
  void run();

  HapInfo info_;
  MovReader reader_;
  std::thread worker_;
  std::mutex m_;
  std::condition_variable cv_;
  bool quit_ = false;
  size_t wanted_ = 0, decodedFrame_ = SIZE_MAX, deliveredFrame_ = SIZE_MAX;
  bool hasWanted_ = false;
  std::vector<uint8_t> ready_;  // last decoded frame (guarded by m_)
};

}  // namespace palantir::media
