// Minimal QuickTime (.mov) support for a single video track of intra-only
// frames (Hap). Reads the sample table (stsd/stts/stsc/stsz/stco|co64) so any
// frame can be fetched by index, and writes simple files for test media.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace palantir::media {

struct MovVideoTrack {
  std::string codec;  // FourCC from stsd, e.g. "Hap1", "Hap5", "HapY", "Hap7"
  int width = 0, height = 0;
  uint32_t timescale = 0;
  double fps = 0;
  std::vector<uint64_t> offsets;  // file offset of each sample
  std::vector<uint32_t> sizes;    // byte size of each sample
  size_t frameCount() const { return sizes.size(); }
};

class MovReader {
 public:
  ~MovReader();
  bool open(const std::filesystem::path& path, std::string& error);
  const MovVideoTrack& track() const { return track_; }
  // Reads sample `index` into `out` (resized). Not thread-safe per instance.
  bool readFrame(size_t index, std::vector<uint8_t>& out);

 private:
  bool openImpl(const std::filesystem::path& path, std::string& error);
  std::FILE* f_ = nullptr;
  MovVideoTrack track_;
};

// Writes a one-track .mov. Call addFrame() per encoded sample, then finish().
class MovWriter {
 public:
  bool open(const std::filesystem::path& path, const char fourcc[4], int width, int height,
            uint32_t fpsNum);
  void addFrame(const void* data, size_t size);
  bool finish();

 private:
  std::FILE* f_ = nullptr;
  char fourcc_[4]{};
  int w_ = 0, h_ = 0;
  uint32_t fps_ = 30;
  uint64_t mdatStart_ = 0;
  std::vector<uint64_t> offsets_;
  std::vector<uint32_t> sizes_;
};

}  // namespace palantir::media
